"""Opt-in JSON boundary measurements; never collected by pytest.

Output is an explicit diagnostic edge. Run each case in a fresh process for a
case-specific Windows peak working set. Timing excludes correctness assertions.
"""
import ctypes
import gc
import json
import os
from pathlib import Path
import statistics
import time


def memory():
    class Counters(ctypes.Structure):
        _fields_ = [('cb', ctypes.c_ulong), ('faults', ctypes.c_ulong)] + [
            (n, ctypes.c_size_t) for n in ('peak_ws', 'ws', 'peak_paged', 'paged',
                                         'peak_nonpaged', 'nonpaged', 'pagefile', 'peak_pagefile')]
    c = Counters()
    c.cb = ctypes.sizeof(c)
    handle = ctypes.windll.kernel32.GetCurrentProcess
    handle.restype = ctypes.c_void_p
    get = ctypes.windll.psapi.GetProcessMemoryInfo
    get.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ulong]
    if not get(handle(), ctypes.byref(c), c.cb):
        raise ctypes.WinError()
    return dict(peak_ws_bytes=c.peak_ws, ws_bytes=c.ws,
                peak_commit_bytes=c.peak_pagefile)


def record(name, timings, **metadata):
    q = statistics.quantiles(timings, n=4, method='inclusive')
    result = dict(name=name, ms=timings, median_ms=statistics.median(timings),
                  min_ms=min(timings), max_ms=max(timings), iqr_ms=q[2]-q[0],
                  repetitions=len(timings), pid=os.getpid(), run=os.environ.get('JSONMEAS_RUN','baseline'), **memory(), **metadata)
    with (Path(os.environ['JSONMEAS_OUT']) / 'measurements.jsonl').open('a', encoding='utf-8') as f:
        f.write(json.dumps(result, allow_nan=False) + '\n')
    print(name, f"{result['median_ms']:.6f} ms", flush=True)
    return result


def measure(variants, *, repeats=9, check=lambda name, value: None, inner=1, **metadata):
    """One warm-up each, alternating AB/BA ordering, GC outside timed regions."""
    for name, run in variants.items():
        check(name, run())
    samples = {name: [] for name in variants}
    names = list(variants)
    for i in range(repeats):
        for name in names if i % 2 == 0 else names[::-1]:
            gc.collect()
            begin = time.perf_counter_ns()
            for _ in range(inner):
                result = variants[name]()
            elapsed = (time.perf_counter_ns()-begin)/1e6/inner
            samples[name].append(elapsed)
            check(name, result)
            del result
    return {name: record(name, values, inner=inner, **metadata) for name, values in samples.items()}


def self_check():
    before = memory()
    assert before['peak_ws_bytes'] >= before['ws_bytes'] > 0
    assert statistics.median([9, 1, 5]) == 5


self_check()
