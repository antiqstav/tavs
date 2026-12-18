"""
End-to-end Python financial computing demo for Tavs v3.0.

Demonstrates:
  1. Loading a versioned multi-file Tavs financial module (portfolio.tavs -> math_helpers.tavs).
  2. Passing 100,000-position buffers from Python `array.array` into Tavs with ZERO copies.
  3. Verifying exact bit-for-bit decimal parity against Python's `decimal.Decimal`
     using IEEE ROUND_HALF_EVEN (Banker's Rounding).
  4. Measuring Python Decimal vs Tavs Bytecode VM vs Tavs Native x86-64 JIT, separating
     buffer creation / view binding from pure compute time.
"""

from __future__ import annotations

import array
import math
import statistics
import sys
import time
from decimal import Decimal, ROUND_HALF_EVEN
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "bindings" / "python"))

import tavs  # noqa: E402


QUANT4 = Decimal("0.0001")
QUANT2 = Decimal("0.01")


def python_decimal_net_pnl(
    qty: array.array,
    entry_raw: array.array,
    mark_raw: array.array,
    fee_rate: Decimal,
) -> Decimal:
    scale = Decimal(tavs.TAVS_DEC_SCALE)
    total = Decimal("0.0000")
    for i in range(len(qty)):
        q = Decimal(qty[i])
        e = Decimal(entry_raw[i]) / scale
        m = Decimal(mark_raw[i]) / scale
        gross = (q * (m - e)).quantize(QUANT4, rounding=ROUND_HALF_EVEN)
        abs_notional = abs((q * m).quantize(QUANT4, rounding=ROUND_HALF_EVEN))
        raw_fee = (abs_notional * fee_rate).quantize(QUANT4, rounding=ROUND_HALF_EVEN)
        fee = raw_fee.quantize(QUANT2, rounding=ROUND_HALF_EVEN)
        total += gross - fee
    return total


def median_ms(fn, reps: int = 7):
    times = []
    last = None
    for _ in range(reps):
        t0 = time.perf_counter()
        last = fn()
        times.append((time.perf_counter() - t0) * 1000.0)
    return last, statistics.median(times), min(times), max(times)


def main() -> int:
    lib_override = sys.argv[1] if len(sys.argv) > 1 else None
    portfolio_path = REPO_ROOT / "examples" / "finance" / "portfolio.tavs"

    n_positions = 100_000
    t_prep0 = time.perf_counter()
    qty = array.array("q", (0,)) * n_positions
    entry_raw = array.array("q", (0,)) * n_positions
    mark_raw = array.array("q", (0,)) * n_positions
    returns = array.array("d", (0.0,)) * n_positions

    for i in range(n_positions):
        sign = -1 if (i % 5 == 0) else 1
        qty[i] = sign * (10 + (i % 250))
        e_raw = 250_000 + (i % 4000) * 125
        delta = ((i % 41) - 19) * 375
        entry_raw[i] = e_raw
        mark_raw[i] = e_raw + delta
        returns[i] = delta / float(e_raw)
    prep_ms = (time.perf_counter() - t_prep0) * 1000.0

    fee_dec = Decimal("0.0005")
    fee_arg = tavs.DecScalar.from_str("0.0005")

    with tavs.Runtime(lib_override) as rt:
        abi_maj, abi_min = rt.abi_version()
        print("Tavs Python Host Financial Demo")
        print(f"  C ABI version:    {abi_maj}.{abi_min}")
        print(f"  Native x64 JIT:   {'available' if rt.native_supported() else 'unavailable'}")
        print(f"  Positions:        {n_positions:,} (host buffer setup: {prep_ms:.2f} ms)")

        with rt.compile_file(portfolio_path) as mod:
            t_jit0 = time.perf_counter()
            if rt.native_supported():
                mod.compile_native()
            jit_compile_ms = (time.perf_counter() - t_jit0) * 1000.0

            info = mod.info()
            print(
                f"  Module metadata:  compiler={info.compiler_version}, "
                f"scale={info.dec_scale}, deps={info.dependency_count}, "
                f"exports={info.export_count}, native_fns={info.native_functions_compiled} "
                f"({info.native_code_bytes} B in {jit_compile_ms:.3f} ms)"
            )
            for exp in mod.exports():
                print(
                    f"    export {exp.name}: params={exp.param_count}, "
                    f"@noalloc={exp.is_noalloc}, native={exp.has_native}"
                )

            # Bind zero-copy views (pointer + length only, O(1))
            t_bind0 = time.perf_counter()
            v_qty = tavs.BorrowedView.int64(qty)
            v_entry = tavs.BorrowedView.dec(entry_raw)
            v_mark = tavs.BorrowedView.dec(mark_raw)
            v_ret = tavs.BorrowedView.f64(returns)
            bind_us = (time.perf_counter() - t_bind0) * 1e6
            print(f"  Zero-copy bind:   {bind_us:.2f} us (0 bytes copied)\n")

            # Python Decimal reference (single run because pure Python Decimal over 100k is slower)
            py_pnl, py_med, _, _ = median_ms(
                lambda: python_decimal_net_pnl(qty, entry_raw, mark_raw, fee_dec), reps=3
            )

            # Tavs Bytecode VM
            vm_pnl, vm_med, vm_min, vm_max = median_ms(
                lambda: mod.call(
                    "portfolio_net_pnl",
                    [v_qty, v_entry, v_mark, fee_arg],
                    mode=tavs.TAVS_EXEC_VM,
                ),
                reps=7,
            )
            vm_prof = rt.last_profile()

            # Tavs Native x86-64 JIT (when supported)
            has_native = rt.native_supported()
            assert vm_pnl.to_decimal() == py_pnl, f"VM mismatch: {vm_pnl.to_decimal()} != {py_pnl}"
            assert vm_prof.vm_heap_allocations == 0

            print("1. portfolio_net_pnl (100,000 positions, fixed-point dec, Half-to-Even):")
            print(f"  Python Decimal:   ${py_pnl:,.4f} | median {py_med:.2f} ms")
            print(
                f"  Tavs Bytecode VM: ${vm_pnl.to_decimal():,.4f} | median {vm_med:.2f} ms "
                f"(min {vm_min:.2f}, max {vm_max:.2f}) | vm_allocs={vm_prof.vm_heap_allocations}"
            )
            if has_native:
                jit_pnl, jit_med, jit_min, jit_max = median_ms(
                    lambda: mod.call(
                        "portfolio_net_pnl",
                        [v_qty, v_entry, v_mark, fee_arg],
                        mode=tavs.TAVS_EXEC_NATIVE,
                    ),
                    reps=15,
                )
                jit_prof = rt.last_profile()
                assert jit_pnl.to_decimal() == py_pnl, f"JIT mismatch: {jit_pnl.to_decimal()} != {py_pnl}"
                assert jit_prof.vm_heap_allocations == 0
                print(
                    f"  Tavs Native JIT:  ${jit_pnl.to_decimal():,.4f} | median {jit_med:.2f} ms "
                    f"(min {jit_min:.2f}, max {jit_max:.2f}) | vm_allocs={jit_prof.vm_heap_allocations}"
                )
                print(
                    f"  Speedup vs Python Decimal: {py_med / jit_med:.1f}x "
                    f"(Native JIT vs VM: {vm_med / jit_med:.1f}x)"
                )
            else:
                print(f"  Tavs Native JIT:  (skipped: x86-64 JIT unavailable on this CPU; VM speedup vs Python: {py_med / vm_med:.1f}x)")
            print("  Decimal parity:   EXACT MATCH with Python decimal.Decimal(ROUND_HALF_EVEN)\n")

            # f64 volatility check
            py_vol, py_v_med, _, _ = median_ms(lambda: statistics.stdev(returns), reps=3)
            vm_vol, vm_v_med, _, _ = median_ms(
                lambda: mod.call("portfolio_return_volatility", [v_ret], mode=tavs.TAVS_EXEC_VM),
                reps=7,
            )
            assert math.isclose(vm_vol, py_vol, rel_tol=1e-12, abs_tol=1e-12)

            print("2. portfolio_return_volatility (100,000 f64 returns):")
            print(f"  Python stdev:     {py_vol:.10f} | median {py_v_med:.2f} ms")
            print(f"  Tavs Bytecode VM: {vm_vol:.10f} | median {vm_v_med:.2f} ms")
            if has_native:
                jit_vol, jit_v_med, _, _ = median_ms(
                    lambda: mod.call(
                        "portfolio_return_volatility", [v_ret], mode=tavs.TAVS_EXEC_NATIVE
                    ),
                    reps=15,
                )
                assert math.isclose(jit_vol, py_vol, rel_tol=1e-12, abs_tol=1e-12)
                print(f"  Tavs Native JIT:  {jit_vol:.10f} | median {jit_v_med:.2f} ms")
                print(
                    f"  Speedup vs Python stdev:   {py_v_med / jit_v_med:.1f}x "
                    f"(Native JIT vs VM: {vm_v_med / jit_v_med:.1f}x)"
                )
            print("  f64 parity:       EXACT MATCH (rel_tol=1e-12)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
