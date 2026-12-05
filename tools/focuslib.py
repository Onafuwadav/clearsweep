"""Python access to the C focus library (lib/focus/focus.c) through ctypes.

`make` builds build/libfocus.so from lib/focus/focus.c. This module loads it and calls the C
functions directly, so the scores the host tools report are the C library's own numbers, not a
Python rewrite of the metrics. Only what measurement 6 needs is wrapped: focus_score,
focus_params_default, focus_guard and focus_fit, plus the name functions.

ctypes is Python's standard way to call a function in a C shared library: each C function is
given its argument and return types below, and numpy arrays are passed as plain pointers.
"""
import ctypes
import os
from pathlib import Path

import numpy as np

REPO = Path(__file__).resolve().parent.parent
DEFAULT_SO = REPO / "build" / "libfocus.so"

# The four C metrics, in the order of enum focus_metric in lib/focus/focus.h.
METRICS = ["brenner", "tenengrad", "laplacian", "normvar"]
FOCUS_OK = 0
FOCUS_MAX_FRAMES = 512


class FocusError(Exception):
    """The library could not be loaded, or a call returned FOCUS_EINVAL."""


class Params(ctypes.Structure):
    """struct focus_params, field for field (lib/focus/focus.h)."""
    _fields_ = [
        ("metric", ctypes.c_int),
        ("dark_mean_min", ctypes.c_double),
        ("bright_level_min", ctypes.c_int),
        ("bright_fraction", ctypes.c_double),
        ("max_rejected_fraction", ctypes.c_double),
        ("fit_fraction", ctypes.c_double),
        ("min_rel_range", ctypes.c_double),
    ]


class GuardInfo(ctypes.Structure):
    """struct focus_guard_info."""
    _fields_ = [
        ("mean", ctypes.c_double),
        ("bright_level", ctypes.c_int),
        ("accepted", ctypes.c_int),
    ]


class Result(ctypes.Structure):
    """struct focus_result."""
    _fields_ = [
        ("status", ctypes.c_int),
        ("reason", ctypes.c_int),
        ("n_frames", ctypes.c_int),
        ("n_rejected", ctypes.c_int),
        ("n_fit", ctypes.c_int),
        ("best", ctypes.c_int),
        ("threshold", ctypes.c_double),
        ("a", ctypes.c_double),
        ("b", ctypes.c_double),
        ("c", ctypes.c_double),
        ("z_ref", ctypes.c_double),
        ("peak_z", ctypes.c_double),
    ]


_U8P = ctypes.POINTER(ctypes.c_uint8)
_DP = ctypes.POINTER(ctypes.c_double)


class FocusLib:
    """The loaded library. One instance per process is enough."""

    def __init__(self, path=None):
        path = Path(path or os.environ.get("CLEARSWEEP_LIBFOCUS", DEFAULT_SO))
        if not path.is_file():
            raise FocusError(f"{path} not found; run make first")
        try:
            lib = ctypes.CDLL(str(path))
        except OSError as e:
            raise FocusError(f"cannot load {path}: {e}") from None
        self.path = path
        lib.focus_score.argtypes = [ctypes.c_int, _U8P, ctypes.c_int, ctypes.c_int, _DP]
        lib.focus_score.restype = ctypes.c_int
        lib.focus_params_default.argtypes = [ctypes.POINTER(Params)]
        lib.focus_params_default.restype = None
        lib.focus_guard.argtypes = [ctypes.POINTER(Params), _U8P, ctypes.c_int, ctypes.c_int,
                                    ctypes.POINTER(GuardInfo)]
        lib.focus_guard.restype = ctypes.c_int
        lib.focus_fit.argtypes = [ctypes.POINTER(Params), _DP, _DP, _U8P, ctypes.c_int, _U8P,
                                  ctypes.POINTER(Result)]
        lib.focus_fit.restype = ctypes.c_int
        for fn in ("focus_metric_name", "focus_status_name", "focus_reason_name"):
            getattr(lib, fn).argtypes = [ctypes.c_int]
            getattr(lib, fn).restype = ctypes.c_char_p
        self._lib = lib
        # The names must match this module's METRICS list, or the enum order has changed.
        names = [self._lib.focus_metric_name(i).decode() for i in range(len(METRICS))]
        if names != METRICS:
            raise FocusError(f"{path}: metric names {names}, expected {METRICS}")

    @staticmethod
    def _image(img):
        a = np.ascontiguousarray(img, dtype=np.uint8)
        if a.ndim != 2:
            raise FocusError("an image must be a 2-D array (rows x columns)")
        return a

    def score(self, metric, img):
        """The C metric's score of a 2-D uint8 image. metric is a name from METRICS."""
        a = self._image(img)
        out = ctypes.c_double()
        h, w = a.shape
        rc = self._lib.focus_score(METRICS.index(metric), a.ctypes.data_as(_U8P), w, h,
                                   ctypes.byref(out))
        if rc != FOCUS_OK:
            raise FocusError(f"focus_score({metric}) returned {rc} for a {w} x {h} image")
        return out.value

    def score_ptr(self, metric_index, a, out):
        """The bare call, for timing: a is a contiguous 2-D uint8 array, out a c_double."""
        h, w = a.shape
        return self._lib.focus_score(metric_index, a.ctypes.data_as(_U8P), w, h,
                                     ctypes.byref(out))

    def default_params(self):
        p = Params()
        self._lib.focus_params_default(ctypes.byref(p))
        return p

    def guard(self, img, params=None):
        """(mean, bright_level, accepted) of the dark-frame guard on one image."""
        a = self._image(img)
        p = params or self.default_params()
        g = GuardInfo()
        h, w = a.shape
        rc = self._lib.focus_guard(ctypes.byref(p), a.ctypes.data_as(_U8P), w, h, ctypes.byref(g))
        if rc != FOCUS_OK:
            raise FocusError(f"focus_guard returned {rc}")
        return g.mean, g.bright_level, bool(g.accepted)

    def fit(self, z, score, accepted, params=None):
        """focus_fit over one sweep. Returns a dict: status, reason, best, n_fit, peak_z, ..."""
        n = len(z)
        if not (len(score) == n and len(accepted) == n) or n > FOCUS_MAX_FRAMES:
            raise FocusError("z, score and accepted must have the same length, at most 512")
        zz = np.ascontiguousarray(z, dtype=np.float64)
        ss = np.ascontiguousarray(score, dtype=np.float64)
        aa = np.ascontiguousarray([1 if x else 0 for x in accepted], dtype=np.uint8)
        in_fit = np.zeros(max(n, 1), dtype=np.uint8)
        p = params or self.default_params()
        r = Result()
        rc = self._lib.focus_fit(ctypes.byref(p), zz.ctypes.data_as(_DP), ss.ctypes.data_as(_DP),
                                 aa.ctypes.data_as(_U8P), n, in_fit.ctypes.data_as(_U8P),
                                 ctypes.byref(r))
        if rc != FOCUS_OK:
            raise FocusError(f"focus_fit returned {rc}")
        return {
            "status": self._lib.focus_status_name(r.status).decode(),
            "reason": self._lib.focus_reason_name(r.reason).decode(),
            "n_rejected": r.n_rejected, "n_fit": r.n_fit, "best": r.best,
            "peak_z": r.peak_z, "in_fit": [bool(x) for x in in_fit[:n]],
        }
