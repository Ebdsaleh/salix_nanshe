"""Single-owner binding for the private x64 launcher. No public listener."""
import ctypes as c
from witness import check

MAX = 24 + 72 * 1024 + 88


class WindowsPort:
    def __init__(self, args):
        exe = args.endpoint.absolute()
        self.dll = c.CDLL(str(exe.with_name("packet_resident.dll")), winmode=0x900)
        self.buffer = c.create_string_buffer(MAX)
        self.handle = c.c_void_p()
        u = c.c_uint32
        pid = u()
        launch = self.dll.resident_begin if getattr(args, "transition", False) else self.dll.resident_start
        gpu = getattr(args, "gpu_layers", 0)
        if gpu:
            launch = self.dll.resident_cuda
        wall = getattr(args, "generation_ms", None)
        if wall:
            launch = self.dll.resident_longform_v1
        launch.argtypes = [
            c.POINTER(c.c_void_p), c.c_wchar_p, c.c_wchar_p, c.c_char_p, c.c_char_p,
            c.c_wchar_p, u, u, u, u] + [u] * (6 if wall else 4 if gpu else 0) + [c.POINTER(u)]
        self.dll.resident_io.argtypes = [c.c_void_p, c.c_char, c.c_void_p, u, u]
        self.dll.resident_close.argtypes = [c.c_void_p]
        values = (args.threads, args.tokens, args.pool_mib or 0)
        if gpu or wall:
            values += (gpu, args.cuda_key, args.pool_vram_mib or 0, int(getattr(args, "transition", False)))
        if wall:
            values += (args.context, wall)
        check(all(0 <= v < 2**32 for v in values))
        if launch(c.byref(self.handle), str(exe), str(args.store.absolute()),
                                   args.key.encode(), args.pin.encode(), str(args.model.absolute()),
                                   args.profile == "qwen4", *values, c.byref(pid)):
            raise RuntimeError("Windows resident startup failed")
        self.pid = pid.value
        self.timeout = 5

    def io(self, action, timeout=5, data=None):
        check(self.handle and timeout > 0)
        size = MAX if data is None else len(data)
        check(0 < size <= MAX)
        n = self.dll.resident_io(self.handle, action, self.buffer if data is None else data,
                                 size, max(1, min(int(timeout * 1000), 250000)))
        if not 0 <= n <= size:
            raise RuntimeError("resident operation failed " + action.decode())
        return self.buffer[:n] if action in (b"B", b"R", b"H") else n

    def poll(self):
        # identity() checks the pinned process handle and fails closed on exit.
        self.io(b"I")
        return None

    def saved(self, _path):
        return self.io(b"H")

    def settimeout(self, seconds):
        self.timeout = seconds

    def send(self, data):
        return self.io(b"W", self.timeout, data)

    def shutdown(self, _direction):
        self.io(b"F")

    def close(self):
        # A turn ends with its authenticated Done record. Keep control open.
        pass

    def retire(self):
        handle, self.handle = self.handle, None
        return self.dll.resident_close(handle)


def console_line():
    """Read Unicode console input independently of the active ANSI codepage."""
    k = c.WinDLL("kernel32", use_last_error=True)
    k.GetStdHandle.argtypes = [c.c_uint32]
    k.GetStdHandle.restype = c.c_void_p
    k.ReadConsoleW.argtypes = [c.c_void_p, c.c_void_p, c.c_uint32, c.POINTER(c.c_uint32), c.c_void_p]
    buf = c.create_unicode_buffer(4112)
    count = c.c_uint32()
    if not k.ReadConsoleW(k.GetStdHandle(-10), buf, 4111, c.byref(count), None):
        raise c.WinError(c.get_last_error())
    return buf[:count.value].rstrip("\r\n").encode("utf-8")
