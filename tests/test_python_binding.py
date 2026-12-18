"""Automated Python binding test suite for Tavs v3.0 C ABI (run via CTest)."""

from __future__ import annotations

import array
import math
import sys
import tempfile
from decimal import Decimal
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "bindings" / "python"))

import tavs  # noqa: E402


def main() -> int:
    lib_path = sys.argv[1] if len(sys.argv) > 1 else None
    portfolio_src = REPO_ROOT / "examples" / "finance" / "portfolio.tavs"

    with tavs.Runtime(lib_path) as rt:
        assert rt.abi_version() == (1, 0)

        # 1. Compile multi-file module, save stripped .tbc v3.0, reload fresh
        with tempfile.TemporaryDirectory() as tmp:
            tbc_file = Path(tmp) / "portfolio_stripped.tbc"
            with rt.compile_file(portfolio_src) as mod:
                mod.save_tbc(tbc_file, include_debug=False)

            with rt.load_tbc_file(tbc_file) as mod:
                info = mod.info()
                assert info.compiler_version == "3.0.0"
                assert info.dec_scale == 10000
                assert info.export_count == 3
                assert info.dependency_count == 1

                if rt.native_supported():
                    mod.compile_native()

                qty = array.array("q", [100, -50, 200])
                entry = array.array("q", [1_000_000, 2_000_000, 500_000])  # 100, 200, 50
                mark = array.array("q", [1_050_000, 1_900_000, 525_000])   # 105, 190, 52.5
                returns = array.array("d", [0.05, -0.05, 0.05])
                fee_rate = tavs.DecScalar.from_str("0.0010")

                v_qty = tavs.BorrowedView.int64(qty)
                v_entry = tavs.BorrowedView.dec(entry)
                v_mark = tavs.BorrowedView.dec(mark)
                v_ret = tavs.BorrowedView.f64(returns)

                vm_pnl = mod.call(
                    "portfolio_net_pnl",
                    [v_qty, v_entry, v_mark, fee_rate],
                    mode=tavs.TAVS_EXEC_VM,
                )
                p_vm = rt.last_profile()
                assert p_vm.vm_heap_allocations == 0
                assert p_vm.borrowed_views_bound == 3
                assert not p_vm.executed_native

                # Gross: 500 + 500 + 500 = 1500.0000
                # Fees: 0.1% of (10500, 9500, 10500) = 10.50 + 9.50 + 10.50 = 30.50
                # Net: 1469.5000
                assert vm_pnl.to_decimal() == Decimal("1469.5000")

                if rt.native_supported():
                    jit_pnl = mod.call(
                        "portfolio_net_pnl",
                        [v_qty, v_entry, v_mark, fee_rate],
                        mode=tavs.TAVS_EXEC_NATIVE,
                    )
                    p_jit = rt.last_profile()
                    assert jit_pnl == vm_pnl
                    assert p_jit.vm_heap_allocations == 0
                    assert p_jit.executed_native

                    vm_vol = mod.call(
                        "portfolio_return_volatility", [v_ret], mode=tavs.TAVS_EXEC_VM
                    )
                    jit_vol = mod.call(
                        "portfolio_return_volatility", [v_ret], mode=tavs.TAVS_EXEC_NATIVE
                    )
                    assert math.isclose(vm_vol, jit_vol, rel_tol=1e-12)

                # Calling non-exported internal helper raises TavsError
                try:
                    mod.call("calc_fee", [fee_rate, fee_rate])
                    raise AssertionError("Expected TavsError for non-exported function")
                except tavs.TavsError as err:
                    assert err.status == 5  # TAVS_ERR_NOT_FOUND

        # 2. Test inline compile_source + runtime error handling + limits
        with rt.compile_source(
            "export @noalloc fn bad_loop() -> int { let i = 0; while true { i = i + 1; } return i; }"
        ) as mod:
            if rt.native_supported():
                mod.compile_native()
            rt.set_limits(max_instructions=500, max_frame_depth=32)
            for m in ([tavs.TAVS_EXEC_VM, tavs.TAVS_EXEC_NATIVE] if rt.native_supported() else [tavs.TAVS_EXEC_VM]):
                try:
                    mod.call("bad_loop", [], mode=m)
                    raise AssertionError("Expected budget exhaustion error")
                except tavs.TavsError as err:
                    assert err.status == 7  # TAVS_ERR_RUNTIME
            rt.set_limits(0, 1024)

    print("[PASS] python_binding_tests")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
