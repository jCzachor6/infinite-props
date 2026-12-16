#include <iprop.h>
#include <jni.h>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
struct Failure {
    iprop_error_ex error{};
    char message[8192]{};
    Failure() {
        iprop_error_ex_init(&error, sizeof(error));
        error.message_buffer = message;
        error.message_capacity = sizeof(message);
    }
    void check(iprop_status_ex status) { if (status != IPROP_EX_OK) throw *this; }
};

using Parameters = std::unique_ptr<iprop_parameters, decltype(&iprop_parameters_free)>;
struct Context {
    std::unique_ptr<iprop_program, decltype(&iprop_program_free)> program{nullptr, iprop_program_free};
    Parameters parameters{nullptr, iprop_parameters_free};
};
Context& context(jlong value) {
    if (value == 0) throw std::invalid_argument("Program is closed");
    return *reinterpret_cast<Context*>(static_cast<std::uintptr_t>(value));
}
iprop_result* result(jlong value) { return reinterpret_cast<iprop_result*>(static_cast<std::uintptr_t>(value)); }
jlong pointer(const void* value) { return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(value)); }

jbyteArray bytes(JNIEnv* env, const void* data, std::uint64_t size) {
    if (size > static_cast<std::uint64_t>(std::numeric_limits<jsize>::max())) throw std::length_error("JNI array is too large");
    auto array = env->NewByteArray(static_cast<jsize>(size));
    if (array && size) env->SetByteArrayRegion(array, 0, static_cast<jsize>(size), static_cast<const jbyte*>(data));
    return array;
}
jlongArray longs(JNIEnv* env, std::initializer_list<jlong> values) {
    auto array = env->NewLongArray(static_cast<jsize>(values.size()));
    if (array) env->SetLongArrayRegion(array, 0, static_cast<jsize>(values.size()), values.begin());
    return array;
}
jlong bits(float value) { return std::bit_cast<std::uint32_t>(value); }
jlong color(iprop_color_rgba8 c) { return (std::uint32_t(c.r) << 24) | (std::uint32_t(c.g) << 16) | (std::uint32_t(c.b) << 8) | c.a; }

// NewStringUTF uses modified UTF-8. Decode ordinary byte-counted UTF-8 through
// java.lang.String instead, preserving Unicode and embedded U+0000.
jstring string(JNIEnv* env, const char* data) {
    auto encoded = bytes(env, data, std::strlen(data));
    if (!encoded) return nullptr;
    auto klass = env->FindClass("java/lang/String");
    if (!klass) return nullptr;
    auto ctor = env->GetMethodID(klass, "<init>", "([BLjava/lang/String;)V");
    if (!ctor) return nullptr;
    auto encoding = env->NewStringUTF("UTF-8");
    if (!encoding) return nullptr;
    return static_cast<jstring>(env->NewObject(klass, ctor, encoded, encoding));
}

template<class R, class F> R guarded(JNIEnv* env, F body) {
    try { return body(); }
    catch (const Failure& failure) {
        const auto& e = failure.error;
        auto message = string(env, failure.message);
        if (!message) return R{};
        auto klass = env->FindClass("dev/infiniteprops/IpropException");
        if (!klass) return R{};
        auto ctor = env->GetMethodID(klass, "<init>", "(Ljava/lang/String;IIIJIIIIIZ)V");
        if (!ctor) return R{};
        auto exception = static_cast<jthrowable>(env->NewObject(klass, ctor, message,
            static_cast<jint>(e.status), static_cast<jint>(e.reason), static_cast<jint>(e.stage),
            static_cast<jlong>(e.byte_offset), static_cast<jint>(e.location_flags), static_cast<jint>(e.offset_space),
            static_cast<jint>(e.function_index), static_cast<jint>(e.pc), static_cast<jint>(e.debug_line),
            static_cast<jboolean>(e.message_truncated != 0)));
        if (exception) env->Throw(exception);
    }
    catch (const std::bad_alloc&) { auto klass = env->FindClass("java/lang/OutOfMemoryError"); if (klass) env->ThrowNew(klass, "Infinite Props JNI allocation failed"); }
    catch (const std::exception&) { auto klass = env->FindClass("java/lang/IllegalStateException"); if (klass) env->ThrowNew(klass, "Invalid Infinite Props JNI operation"); }
    return R{};
}

iprop_result_output_view_ex output(jlong value, jint index) {
    Failure f;
    iprop_result_output_view_ex view{};
    iprop_result_output_view_ex_init(&view, sizeof(view));
    f.check(iprop_result_output_get(result(value), static_cast<std::uint32_t>(index), &view, &f.error));
    return view;
}
iprop_output_slot_ex slot(jlong value, jint index) {
    Failure f; iprop_output_slot_ex view{}; iprop_output_slot_ex_init(&view, sizeof(view));
    f.check(iprop_result_output_slot(result(value), static_cast<std::uint32_t>(index), &view, &f.error)); return view;
}
iprop_resource_info_ex resource(jlong value, jint id) {
    Failure f; iprop_resource_info_ex view{}; iprop_resource_info_ex_init(&view, sizeof(view));
    f.check(iprop_result_resource_get(result(value), static_cast<std::uint32_t>(id), &view, &f.error)); return view;
}
iprop_input_info_ex input(jlong value, jint index) {
    Failure f;
    iprop_input_info_ex info{};
    iprop_input_info_ex_init(&info, sizeof(info));
    f.check(iprop_program_input_get(context(value).program.get(), static_cast<std::uint32_t>(index), &info, &f.error));
    return info;
}
iprop_image_view_ex image(jlong value) {
    Failure f;
    iprop_image_view_ex view{};
    iprop_image_view_ex_init(&view, sizeof(view));
    f.check(iprop_result_query_image(result(value), &view, &f.error));
    return view;
}
iprop_aux_image_view_ex auxImage(jlong value, jint index) {
    Failure f; iprop_aux_image_view_ex view{}; iprop_aux_image_view_ex_init(&view, sizeof(view));
    f.check(iprop_result_aux_image_get(result(value), static_cast<std::uint32_t>(index), &view, &f.error)); return view;
}
iprop_aux_image_info_ex declaredImage(jlong value, jint index) {
    Failure f; iprop_aux_image_info_ex info{}; iprop_aux_image_info_ex_init(&info, sizeof(info));
    f.check(iprop_program_aux_image_get(context(value).program.get(), static_cast<std::uint32_t>(index), &info, &f.error)); return info;
}
} // namespace

#define JNI_METHOD(type, name) extern "C" JNIEXPORT type JNICALL Java_dev_infiniteprops_Native_##name

JNI_METHOD(jlong, load)(JNIEnv* env, jobject, jbyteArray data) {
    return guarded<jlong>(env, [&] {
        Failure f;
        iprop_library_info_ex library{};
        iprop_library_info_ex_init(&library, sizeof(library));
        f.check(iprop_library_query_ex(&library, &f.error));
        const std::uint64_t required = IPROP_CAP_PART_OUTPUTS | IPROP_CAP_RESULT_RESOURCES | IPROP_CAP_EXECUTION_LIMITS |
            IPROP_CAP_AUX_IMAGES | IPROP_CAP_DERIVED_NORMAL | IPROP_CAP_MESH_REGIONS;
        if (library.api_major != 0 || library.api_minor < 9 || library.abi_major != 0 || library.abi_minor != 6 ||
            (library.capabilities & required) != required)
            throw std::invalid_argument("C API 0.9 / ABI 0.6 with typed results, cancellation, auxiliary images and mesh regions required");
        auto owner = std::make_unique<Context>();
        const auto count = env->GetArrayLength(data);
        std::vector<std::uint8_t> buffer(static_cast<std::size_t>(count) + 1);
        env->GetByteArrayRegion(data, 0, count, reinterpret_cast<jbyte*>(buffer.data()));
        if (env->ExceptionCheck()) return jlong{};
        iprop_program* program = nullptr;
        f.check(iprop_program_load_ex(buffer.data(), static_cast<std::uint64_t>(count), &program, &f.error));
        owner->program.reset(program);
        return pointer(owner.release());
    });
}
JNI_METHOD(void, close)(JNIEnv*, jobject, jlong value) { delete reinterpret_cast<Context*>(static_cast<std::uintptr_t>(value)); }
JNI_METHOD(jlongArray, metadata)(JNIEnv* env, jobject, jlong value) {
    return guarded<jlongArray>(env, [&] {
        Failure f; iprop_program_info_ex m{}; iprop_program_info_ex_init(&m, sizeof(m));
        f.check(iprop_program_query(context(value).program.get(), &m, &f.error));
        return longs(env, {m.size_x, m.size_y, bits(m.origin_x), bits(m.origin_y),
            m.has_emission, color(m.emission_color), bits(m.emission_offset_x), bits(m.emission_offset_y), bits(m.emission_radius), m.container_flags});
    });
}
JNI_METHOD(jint, inputCount)(JNIEnv* env, jobject, jlong value) {
    return guarded<jint>(env, [&] { Failure f; std::uint32_t count = 0;
        f.check(iprop_program_input_count(context(value).program.get(), &count, &f.error)); return static_cast<jint>(count); });
}
JNI_METHOD(jlongArray, inputInfo)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jlongArray>(env, [&] { auto v = input(value, index);
        return longs(env, {v.type, v.type == 0 ? color(v.color_default) : v.type == 1 ? bits(v.f32_default) : jlong(v.u32_default)}); });
}
JNI_METHOD(jbyteArray, inputName)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { auto v = input(value, index); return bytes(env, v.name.data, v.name.byte_count); });
}
JNI_METHOD(void, begin)(JNIEnv* env, jobject, jlong value) {
    guarded<int>(env, [&] { Failure f; auto& c = context(value); iprop_parameters* p = nullptr;
        f.check(iprop_parameters_create(c.program.get(), &p, &f.error)); c.parameters.reset(p); return 0; });
}
JNI_METHOD(void, end)(JNIEnv* env, jobject, jlong value) { guarded<int>(env, [&] { context(value).parameters.reset(); return 0; }); }
JNI_METHOD(void, set)(JNIEnv* env, jobject, jlong value, jbyteArray name, jint type, jint raw) {
    guarded<int>(env, [&] {
        Failure f; const auto count = env->GetArrayLength(name);
        std::vector<char> buffer(static_cast<std::size_t>(count));
        if (count) env->GetByteArrayRegion(name, 0, count, reinterpret_cast<jbyte*>(buffer.data()));
        if (env->ExceptionCheck()) return 0;
        iprop_utf8_view view{buffer.data(), static_cast<std::uint32_t>(count)};
        auto* p = context(value).parameters.get();
        const auto u = static_cast<std::uint32_t>(raw);
        if (type == 0) f.check(iprop_parameters_set_color_named(p, view,
            {std::uint8_t(u >> 24), std::uint8_t(u >> 16), std::uint8_t(u >> 8), std::uint8_t(u)}, &f.error));
        else if (type == 1) f.check(iprop_parameters_set_f32_named(p, view, std::bit_cast<float>(u), &f.error));
        else f.check(iprop_parameters_set_u32_named(p, view, u, &f.error));
        return 0;
    });
}
// derive selects a derived normal image; its three floats travel as raw bits.
// A null indices array means no mesh; otherwise the region arrays run in
// parallel: names as UTF-8, triangles and six UVs per triangle.
JNI_METHOD(jlong, generate)(JNIEnv* env, jobject, jlong value, jint seed, jint width, jint height, jlong cancellation,
                            jboolean derive, jint depth, jint rounding, jint detail, jintArray indices, jfloatArray uvs,
                            jobjectArray names, jobjectArray triangles, jobjectArray locals) {
    return guarded<jlong>(env, [&] { Failure f; auto& c = context(value);
        std::vector<std::uint32_t> indexBuffer;
        std::vector<float> uvBuffer;
        std::vector<std::string> nameBuffers;
        std::vector<std::vector<iprop_mesh_triangle>> triangleBuffers;
        std::vector<iprop_mesh_region> regions;
        iprop_mesh_ex mesh{}; iprop_mesh_ex_init(&mesh, sizeof(mesh));
        if (indices != nullptr) {
            indexBuffer.resize(static_cast<std::size_t>(env->GetArrayLength(indices)));
            if (!indexBuffer.empty()) env->GetIntArrayRegion(indices, 0, static_cast<jsize>(indexBuffer.size()), reinterpret_cast<jint*>(indexBuffer.data()));
            uvBuffer.resize(static_cast<std::size_t>(env->GetArrayLength(uvs)));
            if (!uvBuffer.empty()) env->GetFloatArrayRegion(uvs, 0, static_cast<jsize>(uvBuffer.size()), uvBuffer.data());
            const auto count = static_cast<std::size_t>(env->GetArrayLength(names));
            triangleBuffers.resize(count);
            for (std::size_t r = 0; r < count; ++r) {
                auto name = static_cast<jbyteArray>(env->GetObjectArrayElement(names, static_cast<jsize>(r)));
                auto places = static_cast<jintArray>(env->GetObjectArrayElement(triangles, static_cast<jsize>(r)));
                auto corners = static_cast<jfloatArray>(env->GetObjectArrayElement(locals, static_cast<jsize>(r)));
                if (env->ExceptionCheck()) return jlong{};
                std::string text(static_cast<std::size_t>(env->GetArrayLength(name)), '\0');
                if (!text.empty()) env->GetByteArrayRegion(name, 0, static_cast<jsize>(text.size()), reinterpret_cast<jbyte*>(text.data()));
                std::vector<jint> placeBuffer(static_cast<std::size_t>(env->GetArrayLength(places)));
                if (!placeBuffer.empty()) env->GetIntArrayRegion(places, 0, static_cast<jsize>(placeBuffer.size()), placeBuffer.data());
                std::vector<float> cornerBuffer(static_cast<std::size_t>(env->GetArrayLength(corners)));
                if (!cornerBuffer.empty()) env->GetFloatArrayRegion(corners, 0, static_cast<jsize>(cornerBuffer.size()), cornerBuffer.data());
                env->DeleteLocalRef(name); env->DeleteLocalRef(places); env->DeleteLocalRef(corners);
                if (cornerBuffer.size() != placeBuffer.size() * 6)
                    throw std::invalid_argument("a mesh region needs six UVs per triangle");
                for (std::size_t t = 0; t < placeBuffer.size(); ++t) {
                    iprop_mesh_triangle triangle{};
                    triangle.triangle_index = static_cast<std::uint32_t>(placeBuffer[t]);
                    std::memcpy(triangle.local_uv, cornerBuffer.data() + t * 6, sizeof(triangle.local_uv));
                    triangleBuffers[r].push_back(triangle);
                }
                nameBuffers.push_back(std::move(text));
            }
            if (uvBuffer.size() != indexBuffer.size() * 2) throw std::invalid_argument("a mesh needs two UVs per index");
            for (std::size_t r = 0; r < count; ++r)
                regions.push_back({{nameBuffers[r].data(), static_cast<std::uint32_t>(nameBuffers[r].size())},
                                   triangleBuffers[r].data(), triangleBuffers[r].size()});
            mesh.indices = indexBuffer.data(); mesh.index_count = indexBuffer.size();
            mesh.global_uvs = uvBuffer.data();
            mesh.regions = regions.data(); mesh.region_count = static_cast<std::uint32_t>(regions.size());
        }
        iprop_generate_options_ex options{}; iprop_generate_options_ex_init(&options, sizeof(options));
        options.flags = IPROP_GENERATE_PART_OUTPUTS;
        options.seed = static_cast<std::uint32_t>(seed); options.size_x = static_cast<std::uint32_t>(width); options.size_y = static_cast<std::uint32_t>(height);
        iprop_execution_limits_ex limits{}; iprop_execution_limits_ex_init(&limits, sizeof(limits));
        limits.cancellation = reinterpret_cast<iprop_cancellation*>(static_cast<std::uintptr_t>(cancellation));
        iprop_derived_normal_ex request{}; iprop_derived_normal_ex_init(&request, sizeof(request));
        request.depth = std::bit_cast<float>(depth); request.rounding = std::bit_cast<float>(rounding); request.detail = std::bit_cast<float>(detail);
        iprop_result* generated = nullptr;
        f.check(iprop_generate_mesh(c.program.get(), &options, c.parameters.get(), &limits,
            derive ? &request : nullptr, indices != nullptr ? &mesh : nullptr, &generated, &f.error)); return pointer(generated); });
}
// The root's mesh contract: {has_contract, region_count, draw_count}, then per
// region {optional} and its UTF-8 name, per draw {region, width, height}.
JNI_METHOD(jlongArray, meshContract)(JNIEnv* env, jobject, jlong value) {
    return guarded<jlongArray>(env, [&] { Failure f; iprop_mesh_contract_ex m{}; iprop_mesh_contract_ex_init(&m, sizeof(m));
        f.check(iprop_program_mesh_contract(context(value).program.get(), &m, &f.error));
        return longs(env, {m.has_contract, m.region_count, m.draw_count}); });
}
JNI_METHOD(jboolean, meshRegionOptional)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jboolean>(env, [&] { Failure f; iprop_mesh_region_info_ex r{}; iprop_mesh_region_info_ex_init(&r, sizeof(r));
        f.check(iprop_program_mesh_region_get(context(value).program.get(), static_cast<std::uint32_t>(index), &r, &f.error));
        return static_cast<jboolean>(r.optional != 0); });
}
JNI_METHOD(jbyteArray, meshRegionName)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { Failure f; iprop_mesh_region_info_ex r{}; iprop_mesh_region_info_ex_init(&r, sizeof(r));
        f.check(iprop_program_mesh_region_get(context(value).program.get(), static_cast<std::uint32_t>(index), &r, &f.error));
        return bytes(env, r.name.data, r.name.byte_count); });
}
JNI_METHOD(jlongArray, meshDrawInfo)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jlongArray>(env, [&] { Failure f; iprop_mesh_draw_info_ex d{}; iprop_mesh_draw_info_ex_init(&d, sizeof(d));
        f.check(iprop_program_mesh_draw_get(context(value).program.get(), static_cast<std::uint32_t>(index), &d, &f.error));
        return longs(env, {d.region_index, d.width, d.height}); });
}
JNI_METHOD(jint, declaredImageCount)(JNIEnv* env, jobject, jlong value) {
    return guarded<jint>(env, [&] { Failure f; std::uint32_t count = 0;
        f.check(iprop_program_aux_image_count(context(value).program.get(), &count, &f.error)); return static_cast<jint>(count); });
}
JNI_METHOD(jlongArray, declaredImageInfo)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jlongArray>(env, [&] { const auto v = declaredImage(value, index); return longs(env, {v.image_index, v.kind}); });
}
JNI_METHOD(jbyteArray, declaredImageName)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { const auto v = declaredImage(value, index); return bytes(env, v.name.data, v.name.byte_count); });
}
JNI_METHOD(jint, auxImageCount)(JNIEnv* env, jobject, jlong value) {
    return guarded<jint>(env, [&] { Failure f; std::uint32_t count = 0;
        f.check(iprop_result_aux_image_count(result(value), &count, &f.error)); return static_cast<jint>(count); });
}
JNI_METHOD(jlongArray, auxImageInfo)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jlongArray>(env, [&] { const auto v = auxImage(value, index);
        return longs(env, {v.image_index, v.kind, v.source, v.width, v.height, static_cast<jlong>(v.row_stride),
            v.pixel_format, v.alpha_mode, v.origin}); });
}
JNI_METHOD(jbyteArray, auxImageName)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { const auto v = auxImage(value, index); return bytes(env, v.name.data, v.name.byte_count); });
}
JNI_METHOD(jbyteArray, auxImagePixels)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { const auto v = auxImage(value, index); return bytes(env, v.pixels, v.byte_count); });
}
JNI_METHOD(jlong, createCancellation)(JNIEnv* env, jobject) {
    return guarded<jlong>(env, [&] { Failure f; iprop_cancellation* token = nullptr;
        f.check(iprop_cancellation_create(&token, &f.error)); return pointer(token); });
}
JNI_METHOD(void, cancel)(JNIEnv*, jobject, jlong value) {
    iprop_cancellation_cancel(reinterpret_cast<iprop_cancellation*>(static_cast<std::uintptr_t>(value)));
}
JNI_METHOD(jboolean, isCancelled)(JNIEnv*, jobject, jlong value) {
    return static_cast<jboolean>(iprop_cancellation_is_cancelled(reinterpret_cast<iprop_cancellation*>(static_cast<std::uintptr_t>(value))) != 0);
}
JNI_METHOD(void, freeCancellation)(JNIEnv*, jobject, jlong value) {
    iprop_cancellation_free(reinterpret_cast<iprop_cancellation*>(static_cast<std::uintptr_t>(value)));
}
JNI_METHOD(void, freeResult)(JNIEnv*, jobject, jlong value) { iprop_result_free(result(value)); }
JNI_METHOD(jlongArray, imageInfo)(JNIEnv* env, jobject, jlong value) {
    return guarded<jlongArray>(env, [&] { auto v = image(value); return longs(env, {v.width, v.height,
        static_cast<jlong>(v.row_stride), v.pixel_format, v.alpha_mode, v.origin}); });
}
JNI_METHOD(jbyteArray, pixels)(JNIEnv* env, jobject, jlong value) {
    return guarded<jbyteArray>(env, [&] { auto v = image(value); return bytes(env, v.pixels, v.byte_count); });
}
JNI_METHOD(jlongArray, statistics)(JNIEnv* env, jobject, jlong value) {
    return guarded<jlongArray>(env, [&] { Failure f; iprop_result_stats_ex s{}; iprop_result_stats_ex_init(&s, sizeof(s));
        f.check(iprop_result_query_stats(result(value), &s, &f.error));
        return longs(env, {static_cast<jlong>(s.image_byte_count), static_cast<jlong>(s.output_element_count)}); });
}
JNI_METHOD(jint, outputCount)(JNIEnv* env, jobject, jlong value) {
    return guarded<jint>(env, [&] { Failure f; std::uint32_t count = 0;
        f.check(iprop_result_output_count(result(value), &count, &f.error)); return static_cast<jint>(count); });
}
JNI_METHOD(jlongArray, outputInfo)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jlongArray>(env, [&] { auto v = slot(value, index); return longs(env, {v.owner, v.kind, v.is_list, v.element_count}); });
}
JNI_METHOD(jbyteArray, outputName)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jbyteArray>(env, [&] { auto v = slot(value, index); return bytes(env, v.name.data, v.name.byte_count); });
}
JNI_METHOD(jintArray, outputValues)(JNIEnv* env, jobject, jlong value, jint index) {
    return guarded<jintArray>(env, [&] {
        auto v = output(value, index);
        const auto count = static_cast<std::size_t>(v.element_count) * v.stride_floats;
        if (count > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) throw std::length_error("Output is too large");
        std::vector<jint> packed(count);
        if (count) std::memcpy(packed.data(), v.values, count * sizeof(float));
        auto array = env->NewIntArray(static_cast<jsize>(count));
        if (array && count) env->SetIntArrayRegion(array, 0, static_cast<jsize>(count), packed.data());
        return array;
    });
}

JNI_METHOD(jlongArray, partInfo)(JNIEnv* env, jobject, jlong value, jint slotIndex, jint index) {
    return guarded<jlongArray>(env, [&] {
        Failure f; iprop_part_snapshot_ex p{}; iprop_part_snapshot_ex_init(&p, sizeof(p));
        f.check(iprop_result_output_part(result(value), static_cast<std::uint32_t>(slotIndex), static_cast<std::uint32_t>(index), &p, &f.error));
        // Fixed JNI argument bridge, not a persisted/exported result format.
        return longs(env, {p.output_index,p.element_index,p.id,p.source_id,p.shape_kind,p.appearance_kind,
            p.shape_resource,p.region_index,p.texture_resource,color(p.tint),p.d4,p.translation_x,p.translation_y,
            bits(p.source_scale.x),bits(p.source_scale.y),bits(p.target_scale.x),bits(p.target_scale.y),
            bits(p.source_anchor.x),bits(p.source_anchor.y),bits(p.center.x),bits(p.center.y),
            bits(p.bounds_origin.x),bits(p.bounds_origin.y),bits(p.bounds_size.x),bits(p.bounds_size.y),
            p.source_d4,p.source_origin_x,p.source_origin_y,p.texture_d4,p.texture_origin_x,p.texture_origin_y});
    });
}
JNI_METHOD(jint, resourceCount)(JNIEnv* env, jobject, jlong value) {
    return guarded<jint>(env, [&] { Failure f; std::uint32_t count = 0;
        f.check(iprop_result_resource_count(result(value), &count, &f.error)); return static_cast<jint>(count); });
}
JNI_METHOD(jlongArray, resourceInfo)(JNIEnv* env, jobject, jlong value, jint id) {
    return guarded<jlongArray>(env, [&] { const auto r = resource(value,id);
        return longs(env, {r.resource_id,r.kind,r.pixel_format,r.width,r.height,static_cast<jlong>(r.row_stride),
            static_cast<jlong>(r.byte_count),bits(r.scale.x),bits(r.scale.y),r.vertex_count,r.edge_count,r.ring_count,r.region_count}); });
}
JNI_METHOD(jbyteArray, resourcePixels)(JNIEnv* env, jobject, jlong value, jint id) {
    return guarded<jbyteArray>(env, [&] { const auto r = resource(value,id); return bytes(env,r.data,r.byte_count); });
}
JNI_METHOD(jlongArray, ringInfo)(JNIEnv* env, jobject, jlong value, jint id, jint index) {
    return guarded<jlongArray>(env, [&] { Failure f; iprop_ring_info_ex r{}; iprop_ring_info_ex_init(&r,sizeof(r));
        f.check(iprop_result_resource_ring(result(value),static_cast<std::uint32_t>(id),static_cast<std::uint32_t>(index),&r,&f.error));
        return longs(env,{r.ring_index,r.vertex_count,r.parent_ring,r.is_hole}); });
}
JNI_METHOD(jintArray, ringVertices)(JNIEnv* env, jobject, jlong value, jint id, jint index) {
    return guarded<jintArray>(env, [&] { Failure f; iprop_ring_info_ex r{}; iprop_ring_info_ex_init(&r,sizeof(r));
        f.check(iprop_result_resource_ring(result(value),static_cast<std::uint32_t>(id),static_cast<std::uint32_t>(index),&r,&f.error));
        std::vector<iprop_point_value> vertices(r.vertex_count);
        if (!vertices.empty()) f.check(iprop_result_resource_ring_copy_vertices(result(value),static_cast<std::uint32_t>(id),
            static_cast<std::uint32_t>(index),vertices.data(),vertices.size()*sizeof(iprop_point_value),&f.error));
        std::vector<jint> packed; packed.reserve(vertices.size()*2);
        for (const auto p : vertices) { packed.push_back(std::bit_cast<jint>(p.x)); packed.push_back(std::bit_cast<jint>(p.y)); }
        auto array=env->NewIntArray(static_cast<jsize>(packed.size()));
        if(array&&!packed.empty()) env->SetIntArrayRegion(array,0,static_cast<jsize>(packed.size()),packed.data()); return array;
    });
}
JNI_METHOD(jlongArray, regionInfo)(JNIEnv* env, jobject, jlong value, jint id, jint index) {
    return guarded<jlongArray>(env, [&] { Failure f; iprop_region_info_ex r{}; iprop_region_info_ex_init(&r,sizeof(r));
        f.check(iprop_result_resource_region(result(value),static_cast<std::uint32_t>(id),static_cast<std::uint32_t>(index),&r,&f.error));
        return longs(env,{r.region_index,r.outer_ring,r.hole_count,r.source_id,bits(r.area),bits(r.center.x),bits(r.center.y),
            bits(r.bounds_origin.x),bits(r.bounds_origin.y),bits(r.bounds_size.x),bits(r.bounds_size.y)}); });
}
JNI_METHOD(jintArray, regionHoles)(JNIEnv* env, jobject, jlong value, jint id, jint index) {
    return guarded<jintArray>(env, [&] { Failure f; iprop_region_info_ex r{}; iprop_region_info_ex_init(&r,sizeof(r));
        f.check(iprop_result_resource_region(result(value),static_cast<std::uint32_t>(id),static_cast<std::uint32_t>(index),&r,&f.error));
        std::vector<jint> holes(r.hole_count);
        for(std::uint32_t h=0;h<r.hole_count;++h) {std::uint32_t ring=0;
            f.check(iprop_result_resource_region_hole(result(value),static_cast<std::uint32_t>(id),static_cast<std::uint32_t>(index),h,&ring,&f.error)); holes[h]=std::bit_cast<jint>(ring);}
        auto array=env->NewIntArray(static_cast<jsize>(holes.size()));
        if(array&&!holes.empty()) env->SetIntArrayRegion(array,0,static_cast<jsize>(holes.size()),holes.data()); return array;
    });
}
