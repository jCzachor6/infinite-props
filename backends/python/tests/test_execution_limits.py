"""Cancel a running native generation through ctypes from another thread."""
import gc
import os
from pathlib import Path
from threading import Timer
import unittest
import weakref

from infinite_props import Program, I32, IpropError

FIXTURES = Path(os.environ['IPROP_FIXTURES'])


class ExecutionLimitTests(unittest.TestCase):
    def test_token_is_independent_of_program_lock_and_releases_after_use(self):
        with Program(FIXTURES / 'execution-slow.iprop') as program:
            with self.assertRaises(ValueError):
                program.generate(cancellation=object())
            token = program.cancellation_token()
            self.assertFalse(token.is_cancelled)
            timer = Timer(0.01, token.cancel)
            timer.start()
            try:
                with self.assertRaises(IpropError) as error:
                    program.generate(width=3, height=3, cancellation=token)
                self.assertEqual((error.exception.reason, error.exception.stage), (3016, 4))
                self.assertTrue(error.exception.location_flags & 4, 'cancelled inside the active scan')
            finally:
                timer.join()
            self.assertTrue(token.is_cancelled)
            token.cancel()
            for _ in range(32):
                with self.assertRaises(IpropError) as error:
                    program.generate(inputs={'enabled': I32(0)}, cancellation=token)
                self.assertEqual(error.exception.reason, 3016)
            reference = program.generate(inputs={'enabled': I32(0)})
            self.assertEqual(reference.width, 1)
            pointer = weakref.ref(token)
            del token, timer
            gc.collect()
            self.assertIsNone(pointer())
            self.assertEqual(program.generate(inputs={'enabled': I32(0)}).rgba, reference.rgba)
