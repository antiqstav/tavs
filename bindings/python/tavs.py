"""
Official Python ctypes binding for the Tavs Financial Computing C ABI (tavs_c).

Provides:
  - Explicit Runtime and Module lifecycle management (context managers).
  - Zero-copy borrowed views over standard-library `array.array('q')` (int / dec)
    and `array.array('d')` (f64), or any contiguous 8-byte aligned buffer/NumPy array.
  - Exact fixed-point decimal conversion (`Decimal` <-> scale-4 int64).
  - Structured TavsError exceptions and per-call execution/allocation profiles.
"""

from __future__ import annotations

import array
import ctypes
import os
import sys
from dataclasses import dataclass
from decimal import Decimal
from pathlib import Path
from typing import Any, Optional, Sequence, Tuple, Union

TAVS_DEC_SCALE = 10000

TAVS_OK = 0

TAVS_EXEC_VM = 0
TAVS_EXEC_NATIVE = 1
TAVS_EXEC_AUTO = 2

TAVS_VAL_UNIT = 0
TAVS_VAL_INT = 1
TAVS_VAL_BOOL = 2
TAVS_VAL_DEC = 3
TAVS_VAL_F64 = 4
TAVS_VAL_VIEW_INT = 5
TAVS_VAL_VIEW_DEC = 6
TAVS_VAL_VIEW_F64 = 7


class _TavsViewC(ctypes.Structure):
    _fields_ = [
        ("data", ctypes.c_void_p),
        ("length", ctypes.c_size_t),
    ]


class _TavsValueUnion(ctypes.Union):
    _fields_ = [
        ("i64", ctypes.c_int64),
        ("b", ctypes.c_uint8),
        ("dec_raw", ctypes.c_int64),
        ("f64", ctypes.c_double),
        ("view", _TavsViewC),
    ]


class _TavsValueC(ctypes.Structure):
    _fields_ = [
        ("kind", ctypes.c_uint32),
        ("reserved", ctypes.c_uint32),
        ("as_", _TavsValueUnion),
    ]


class _TavsProfileC(ctypes.Structure):
    _fields_ = [
        ("instructions_executed", ctypes.c_uint64),
        ("vm_heap_allocations", ctypes.c_uint64),
        ("vm_heap_bytes_allocated", ctypes.c_uint64),
        ("vm_peak_live_bytes", ctypes.c_uint64),
        ("gc_collections", ctypes.c_uint64),
        ("gc_total_pause_ms", ctypes.c_double),
        ("gc_max_pause_ms", ctypes.c_double),
        ("borrowed_views_bound", ctypes.c_uint64),
        ("executed_native", ctypes.c_uint32),
        ("reserved", ctypes.c_uint32),
    ]


class _TavsModuleInfoC(ctypes.Structure):
    _fields_ = [
        ("dec_scale", ctypes.c_uint32),
        ("rounding_mode", ctypes.c_uint32),
        ("function_count", ctypes.c_uint32),
        ("export_count", ctypes.c_uint32),
        ("dependency_count", ctypes.c_uint32),
        ("native_functions_compiled", ctypes.c_uint32),
        ("native_code_bytes", ctypes.c_uint64),
        ("compiler_version", ctypes.c_char * 32),
    ]


class _TavsExportInfoC(ctypes.Structure):
    _fields_ = [
        ("name", ctypes.c_char_p),
        ("return_kind", ctypes.c_uint32),
        ("param_count", ctypes.c_uint32),
        ("is_noalloc", ctypes.c_uint32),
        ("has_native", ctypes.c_uint32),
    ]


class TavsError(RuntimeError):
    """Structured error raised when a Tavs C ABI call returns a non-zero status."""

    def __init__(self, status: int, message: str) -> None:
        super().__init__(f"[tavs status={status}] {message}")
        self.status = status
        self.message = message


@dataclass(frozen=True)
class Profile:
    instructions_executed: int
    vm_heap_allocations: int
    vm_heap_bytes_allocated: int
    vm_peak_live_bytes: int
    gc_collections: int
    gc_total_pause_ms: float
    gc_max_pause_ms: float
    borrowed_views_bound: int
    executed_native: bool


@dataclass(frozen=True)
class ModuleInfo:
    compiler_version: str
    dec_scale: int
    rounding_mode: int
    function_count: int
    export_count: int
    dependency_count: int
    native_functions_compiled: int
    native_code_bytes: int


@dataclass(frozen=True)
class ExportInfo:
    name: str
    return_kind: int
    param_count: int
    is_noalloc: bool
    has_native: bool


@dataclass(frozen=True)
class DecScalar:
    """Explicit scale-4 fixed-point decimal argument (raw int64 = value * 10,000)."""

    raw: int

    @classmethod
    def from_str(cls, text: str) -> "DecScalar":
        d = Decimal(text)
        scaled = d * TAVS_DEC_SCALE
        if scaled != int(scaled):
            raise ValueError(f"Decimal '{text}' exceeds scale-4 precision")
        return cls(int(scaled))

    def to_decimal(self) -> Decimal:
        return Decimal(self.raw) / Decimal(TAVS_DEC_SCALE)


class BorrowedView:
    """Zero-copy immutable view over a host-owned contiguous 8-byte aligned buffer."""

    def __init__(self, kind: int, owner: Any, ptr: int, length: int) -> None:
        self.kind = kind
        self._owner = owner  # keeps Python buffer alive for the duration of the call
        self.ptr = ptr
        self.length = length

    @classmethod
    def int64(cls, buf: Union[array.array, Any]) -> "BorrowedView":
        ptr, length = _extract_buffer_ptr(buf, expected_typecodes=("q", "int64"))
        return cls(TAVS_VAL_VIEW_INT, buf, ptr, length)

    @classmethod
    def dec(cls, buf: Union[array.array, Any]) -> "BorrowedView":
        ptr, length = _extract_buffer_ptr(buf, expected_typecodes=("q", "int64"))
        return cls(TAVS_VAL_VIEW_DEC, buf, ptr, length)

    @classmethod
    def f64(cls, buf: Union[array.array, Any]) -> "BorrowedView":
        ptr, length = _extract_buffer_ptr(buf, expected_typecodes=("d", "float64"))
        return cls(TAVS_VAL_VIEW_F64, buf, ptr, length)


def _extract_buffer_ptr(buf: Any, expected_typecodes: Tuple[str, ...]) -> Tuple[int, int]:
    if isinstance(buf, array.array):
        if buf.typecode not in expected_typecodes or buf.itemsize != 8:
            raise TypeError(
                f"Expected array.array with 8-byte typecode in {expected_typecodes}, "
                f"got '{buf.typecode}' (itemsize={buf.itemsize})"
            )
        ptr, length = buf.buffer_info()
        return int(ptr), int(length)
    # Optional NumPy ndarray interoperability without requiring NumPy
    if hasattr(buf, "__array_interface__"):
        iface = buf.__array_interface__
        if iface.get("strides") is not None:
            raise TypeError("Borrowed view requires a C-contiguous buffer")
        ptr = int(iface["data"][0])
        shape = iface["shape"]
        if len(shape) != 1:
            raise TypeError("Borrowed view requires a 1-D contiguous array")
        return ptr, int(shape[0])
    raise TypeError(f"Unsupported zero-copy buffer type: {type(buf).__name__}")


def _find_library(lib_path: Optional[Union[str, os.PathLike[str]]] = None) -> Path:
    if lib_path is not None:
        p = Path(lib_path)
        if p.exists():
            return p
        raise FileNotFoundError(f"Specified Tavs library not found: {p}")

    env_path = os.environ.get("TAVS_C_LIB")
    if env_path and Path(env_path).exists():
        return Path(env_path)

    repo_root = Path(__file__).resolve().parents[2]
    names = ["tavs_c.dll"] if sys.platform == "win32" else ["libtavs_c.so", "libtavs_c.dylib"]
    candidates = [
        repo_root / "build" / "release",
        repo_root / "build" / "debug",
        repo_root / "build",
    ]
    for d in candidates:
        for name in names:
            p = d / name
            if p.exists():
                return p
    raise FileNotFoundError(
        "Could not locate tavs_c shared library. Build Tavs first or set TAVS_C_LIB."
    )


def _load_c_lib(lib_path: Optional[Union[str, os.PathLike[str]]] = None) -> ctypes.CDLL:
    path = _find_library(lib_path)
    lib = ctypes.CDLL(str(path))

    lib.tavs_abi_version.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.POINTER(ctypes.c_uint32)]
    lib.tavs_abi_version.restype = None

    lib.tavs_native_supported.argtypes = []
    lib.tavs_native_supported.restype = ctypes.c_int32

    lib.tavs_runtime_create.argtypes = []
    lib.tavs_runtime_create.restype = ctypes.c_void_p

    lib.tavs_runtime_destroy.argtypes = [ctypes.c_void_p]
    lib.tavs_runtime_destroy.restype = None

    lib.tavs_runtime_set_limits.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32]
    lib.tavs_runtime_set_limits.restype = ctypes.c_int32

    lib.tavs_runtime_last_error.argtypes = [ctypes.c_void_p]
    lib.tavs_runtime_last_error.restype = ctypes.c_char_p

    lib.tavs_runtime_last_profile.argtypes = [ctypes.c_void_p, ctypes.POINTER(_TavsProfileC)]
    lib.tavs_runtime_last_profile.restype = ctypes.c_int32

    lib.tavs_module_compile_source.argtypes = [
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.c_int32,
        ctypes.POINTER(ctypes.c_void_p),
    ]
    lib.tavs_module_compile_source.restype = ctypes.c_int32

    lib.tavs_module_compile_file.argtypes = [
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.c_int32,
        ctypes.POINTER(ctypes.c_void_p),
    ]
    lib.tavs_module_compile_file.restype = ctypes.c_int32

    lib.tavs_module_load_tbc_file.argtypes = [
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.POINTER(ctypes.c_void_p),
    ]
    lib.tavs_module_load_tbc_file.restype = ctypes.c_int32

    lib.tavs_module_save_tbc_file.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.c_int32,
    ]
    lib.tavs_module_save_tbc_file.restype = ctypes.c_int32

    lib.tavs_module_compile_native.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    lib.tavs_module_compile_native.restype = ctypes.c_int32

    lib.tavs_module_get_info.argtypes = [ctypes.c_void_p, ctypes.POINTER(_TavsModuleInfoC)]
    lib.tavs_module_get_info.restype = ctypes.c_int32

    lib.tavs_module_get_export.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        ctypes.POINTER(_TavsExportInfoC),
    ]
    lib.tavs_module_get_export.restype = ctypes.c_int32

    lib.tavs_module_destroy.argtypes = [ctypes.c_void_p]
    lib.tavs_module_destroy.restype = None

    lib.tavs_call.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_char_p,
        ctypes.POINTER(_TavsValueC),
        ctypes.c_size_t,
        ctypes.c_int32,
        ctypes.POINTER(_TavsValueC),
    ]
    lib.tavs_call.restype = ctypes.c_int32

    return lib


class Module:
    """Loaded/compiled Tavs module handle with explicit cleanup."""

    def __init__(self, runtime: "Runtime", handle: int) -> None:
        self._rt = runtime
        self._handle: Optional[int] = handle

    def close(self) -> None:
        if self._handle is not None:
            self._rt._lib.tavs_module_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "Module":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    def _require_handle(self) -> int:
        if self._handle is None:
            raise RuntimeError("Tavs Module has already been closed")
        return self._handle

    def compile_native(self) -> None:
        st = self._rt._lib.tavs_module_compile_native(
            self._rt._require_handle(), self._require_handle()
        )
        self._rt._check(st)

    def save_tbc(self, path: Union[str, os.PathLike[str]], include_debug: bool = True) -> None:
        st = self._rt._lib.tavs_module_save_tbc_file(
            self._rt._require_handle(),
            self._require_handle(),
            os.fsencode(str(path)),
            1 if include_debug else 0,
        )
        self._rt._check(st)

    def info(self) -> ModuleInfo:
        cinfo = _TavsModuleInfoC()
        st = self._rt._lib.tavs_module_get_info(self._require_handle(), ctypes.byref(cinfo))
        self._rt._check(st)
        return ModuleInfo(
            compiler_version=cinfo.compiler_version.decode("utf-8", errors="replace"),
            dec_scale=cinfo.dec_scale,
            rounding_mode=cinfo.rounding_mode,
            function_count=cinfo.function_count,
            export_count=cinfo.export_count,
            dependency_count=cinfo.dependency_count,
            native_functions_compiled=cinfo.native_functions_compiled,
            native_code_bytes=cinfo.native_code_bytes,
        )

    def exports(self) -> list[ExportInfo]:
        info = self.info()
        out: list[ExportInfo] = []
        for idx in range(info.export_count):
            ce = _TavsExportInfoC()
            st = self._rt._lib.tavs_module_get_export(
                self._require_handle(), idx, ctypes.byref(ce)
            )
            self._rt._check(st)
            out.append(
                ExportInfo(
                    name=ce.name.decode("utf-8"),
                    return_kind=ce.return_kind,
                    param_count=ce.param_count,
                    is_noalloc=bool(ce.is_noalloc),
                    has_native=bool(ce.has_native),
                )
            )
        return out

    def call(
        self,
        export_name: str,
        args: Sequence[Any] = (),
        *,
        mode: int = TAVS_EXEC_AUTO,
    ) -> Any:
        n = len(args)
        c_args = (_TavsValueC * n)() if n > 0 else None
        for i, arg in enumerate(args):
            v = c_args[i]
            v.reserved = 0
            if isinstance(arg, BorrowedView):
                v.kind = arg.kind
                v.as_.view.data = arg.ptr
                v.as_.view.length = arg.length
            elif isinstance(arg, DecScalar):
                v.kind = TAVS_VAL_DEC
                v.as_.dec_raw = arg.raw
            elif isinstance(arg, Decimal):
                v.kind = TAVS_VAL_DEC
                v.as_.dec_raw = DecScalar.from_str(str(arg)).raw
            elif isinstance(arg, bool):
                v.kind = TAVS_VAL_BOOL
                v.as_.b = 1 if arg else 0
            elif isinstance(arg, int):
                v.kind = TAVS_VAL_INT
                v.as_.i64 = arg
            elif isinstance(arg, float):
                v.kind = TAVS_VAL_F64
                v.as_.f64 = arg
            else:
                raise TypeError(f"Unsupported Tavs argument type: {type(arg).__name__}")

        out = _TavsValueC()
        st = self._rt._lib.tavs_call(
            self._rt._require_handle(),
            self._require_handle(),
            export_name.encode("utf-8"),
            c_args,
            n,
            mode,
            ctypes.byref(out),
        )
        self._rt._check(st)

        if out.kind == TAVS_VAL_UNIT:
            return None
        if out.kind == TAVS_VAL_INT:
            return int(out.as_.i64)
        if out.kind == TAVS_VAL_BOOL:
            return bool(out.as_.b)
        if out.kind == TAVS_VAL_DEC:
            return DecScalar(int(out.as_.dec_raw))
        if out.kind == TAVS_VAL_F64:
            return float(out.as_.f64)
        raise TavsError(-1, f"Unknown return value kind {out.kind}")


class Runtime:
    """Tavs embedded runtime instance (manages VM state, limits, and profiles)."""

    def __init__(self, lib_path: Optional[Union[str, os.PathLike[str]]] = None) -> None:
        self._lib = _load_c_lib(lib_path)
        handle = self._lib.tavs_runtime_create()
        if not handle:
            raise MemoryError("Failed to allocate tavs_runtime")
        self._handle: Optional[int] = handle

    def close(self) -> None:
        if self._handle is not None:
            self._lib.tavs_runtime_destroy(self._handle)
            self._handle = None

    def __enter__(self) -> "Runtime":
        return self

    def __exit__(self, *_: Any) -> None:
        self.close()

    def __del__(self) -> None:
        try:
            self.close()
        except Exception:
            pass

    def _require_handle(self) -> int:
        if self._handle is None:
            raise RuntimeError("Tavs Runtime has already been closed")
        return self._handle

    def _check(self, status: int) -> None:
        if status != TAVS_OK:
            raw = self._lib.tavs_runtime_last_error(self._handle) if self._handle else b""
            msg = raw.decode("utf-8", errors="replace") if raw else "unknown error"
            raise TavsError(status, msg)

    def abi_version(self) -> Tuple[int, int]:
        maj = ctypes.c_uint32()
        min_ = ctypes.c_uint32()
        self._lib.tavs_abi_version(ctypes.byref(maj), ctypes.byref(min_))
        return int(maj.value), int(min_.value)

    def native_supported(self) -> bool:
        return bool(self._lib.tavs_native_supported())

    def set_limits(self, max_instructions: int = 0, max_frame_depth: int = 1024) -> None:
        st = self._lib.tavs_runtime_set_limits(
            self._require_handle(), max_instructions, max_frame_depth
        )
        self._check(st)

    def last_profile(self) -> Profile:
        cp = _TavsProfileC()
        st = self._lib.tavs_runtime_last_profile(self._require_handle(), ctypes.byref(cp))
        self._check(st)
        return Profile(
            instructions_executed=int(cp.instructions_executed),
            vm_heap_allocations=int(cp.vm_heap_allocations),
            vm_heap_bytes_allocated=int(cp.vm_heap_bytes_allocated),
            vm_peak_live_bytes=int(cp.vm_peak_live_bytes),
            gc_collections=int(cp.gc_collections),
            gc_total_pause_ms=float(cp.gc_total_pause_ms),
            gc_max_pause_ms=float(cp.gc_max_pause_ms),
            borrowed_views_bound=int(cp.borrowed_views_bound),
            executed_native=bool(cp.executed_native),
        )

    def compile_source(
        self, source: str, name: str = "<memory>", optimize: bool = True
    ) -> Module:
        raw = source.encode("utf-8")
        mod_ptr = ctypes.c_void_p()
        st = self._lib.tavs_module_compile_source(
            self._require_handle(),
            name.encode("utf-8"),
            raw,
            len(raw),
            1 if optimize else 0,
            ctypes.byref(mod_ptr),
        )
        self._check(st)
        return Module(self, int(mod_ptr.value))

    def compile_file(
        self, path: Union[str, os.PathLike[str]], optimize: bool = True
    ) -> Module:
        mod_ptr = ctypes.c_void_p()
        st = self._lib.tavs_module_compile_file(
            self._require_handle(),
            os.fsencode(str(path)),
            1 if optimize else 0,
            ctypes.byref(mod_ptr),
        )
        self._check(st)
        return Module(self, int(mod_ptr.value))

    def load_tbc_file(self, path: Union[str, os.PathLike[str]]) -> Module:
        mod_ptr = ctypes.c_void_p()
        st = self._lib.tavs_module_load_tbc_file(
            self._require_handle(),
            os.fsencode(str(path)),
            ctypes.byref(mod_ptr),
        )
        self._check(st)
        return Module(self, int(mod_ptr.value))
