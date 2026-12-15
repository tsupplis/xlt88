"""Close operand/flag gaps left by the legacy diagnostic and arithmetic suite.

Each case observes the full PSW immediately, keeping flag optimisations honest.
The original arithmetic suite retains its exhaustive DAA/INR/DCR checks; this
suite checks every byte-register encoding and preservation by unary operations.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
from itertools import product
from pathlib import Path
import os
import tempfile

# Permit an explicitly selected CPU-validation emulator without changing the
# emulator used by the native console/filesystem suites (see status.md).
cpu = os.environ.get("XLT_CPU_EMU") or "pce-ibmpc"
use_pce = Path(cpu).name == "pce-ibmpc"
if not use_pce:
    os.environ["EMU2"] = cpu

from arith import BATCH, fixture
from toolrun import runner
import pce8088


def groups():
    edges = (0, 8, 15, 16, 127, 128, 255)
    for op in ("add", "adc", "sub", "sbb", "cmp", "ana", "ora", "xra"):
        for form in ("a", "b", "c", "d", "e", "h", "l", "m", "immediate"):
            # A is both source and destination in the accumulator form.
            inputs = [(a, a if form == "a" else b, flags)
                      for a in edges for b in (edges if form != "a" else (0,))
                      for flags in (2, 0xd7)]
            yield op, form, inputs
    for op in ("inr", "dcr"):
        for form in ("a", "b", "c", "d", "e", "h", "l", "m"):
            yield op, form, [(a, 0, flags) for a in edges for flags in (2, 0xd7)]
    for op in ("rlc", "rrc", "ral", "rar", "cma", "stc", "cmc"):
        # Exercise every accumulator and both extremes of preserved flags.
        yield op, "", [(a, 0, flags) for a in range(256) for flags in (2, 0xd7)]


def check(target, flavor, quick, pce):
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        _, build, execute = runner(work, target)
        measured = 0
        pending = []
        if pce:
            pce8088.prepare(work)
            # A deliberately incorrect AF expectation must report the actual
            # case, accumulator and PSW through the fixture's failure path.
            bad = fixture("rlc", "", [(0, 0, 0xd7)]).replace("cpi 214", "cpi 198")
            build("cpufinal", bad, flavor)
            image = pce8088.image(work, "cpufinal", target)
            assert pce8088.run(work, pce, [image]) == [b"000000D6"]
        for op, form, inputs in groups():
            if quick:
                if op != "rlc":
                    continue
                inputs = inputs[:BATCH]
            for start in range(0, len(inputs), BATCH):
                build("cpufinal", fixture(op, form, inputs[start:start+BATCH]), flavor)
                if pce:
                    pending.append((op, form, start, pce8088.image(work, "cpufinal", target)))
                else:
                    output = execute("cpufinal").strip()
                    assert output == b"OK", (target, flavor, op, form, start, output)
            measured += len(inputs)
        if pce:
            outputs = pce8088.run(work, pce, [item[3] for item in pending])
            assert len(outputs) == len(pending)
            for (op, form, start, _), output in zip(pending, outputs):
                assert output == b"OK", (target, flavor, op, form, start, output)
        print(f"{target}/{flavor}: {measured} operand/result/PSW checks passed", flush=True)
        return measured


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--quick", action="store_true", help="first 64 rotate cases only")
    parser.add_argument("--pce", action="store_true", help="use the PCE IBM PC 8088 monitor")
    args = parser.parse_args()
    pce = cpu if use_pce else ("pce-ibmpc" if args.pce else None)
    builds = product(("msdos", "cpm86"), ("nasm", "asm86", "masm3", "drasm86"))
    if pce:
        with ProcessPoolExecutor(4) as pool:
            jobs = [pool.submit(check, target, flavor, args.quick, pce) for target, flavor in builds]
            total = sum(job.result() for job in jobs)
    else:
        total = sum(check(target, flavor, args.quick, None) for target, flavor in builds)
    print(f"CPU closure matrix: {total} checks passed", flush=True)


if __name__ == "__main__":
    main()
