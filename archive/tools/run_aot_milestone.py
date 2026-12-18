"""Build and differentially verify the bounded P3D macOS ARM64 milestone.

The original-byte AMD64 oracle is statically linked and development-only. This
tool does not create executable guest mappings or install/download dependencies.
"""

import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
START, END = 0x7790, 0x77bd
MASK64 = (1 << 64) - 1
FLAGS_MASK = 0xcd5  # CF, PF, AF, ZF, SF, DF, OF: defined/preserved for this slice.


def run(command: list[str], *, input_text: str | None = None) -> subprocess.CompletedProcess:
    result = subprocess.run(command, cwd=ROOT, input=input_text, text=True, capture_output=True)
    if result.returncode:
        raise RuntimeError(f"Command failed ({result.returncode}): {' '.join(command)}\n{result.stdout}{result.stderr}")
    return result


def vectors() -> list[tuple[list[int], int]]:
    result = []
    seeds = [0, 0x0123456789abcdef, MASK64]
    edges = [1,2,3,0x80,0xff,0x100,1<<32,1<<63,MASK64]
    for initial in seeds:
        result.append(([0]*4,initial))
        for position in range(4):
            for value in edges:
                fields = [0]*4
                fields[position] = value
                result.append((fields,initial))
        for bits in range(1,16):
            result.append(([edges[index] if bits & (1<<index) else 0 for index in range(4)],initial))
    rng = random.Random(0x503344)
    for _ in range(256):
        fields = [rng.getrandbits(64) if rng.randrange(3) else 0 for _ in range(4)]
        result.append((fields,rng.getrandbits(64)))
    return result


def mathematical_expectation(fields: list[int], initial: int) -> tuple[int,int]:
    compared = next((value for value in fields if value != 0),0)
    value = (initial & ~0xff) | int(compared != 0)
    flags = (int((compared & 0xff).bit_count() % 2 == 0) << 2 |
             int(compared == 0) << 6 | (compared >> 63) << 7)
    return value,flags


def original_correspondence(elf: bytes, blob: bytes) -> int:
    phoff = struct.unpack_from("<Q",elf,32)[0]
    count = struct.unpack_from("<H",elf,56)[0]
    for index in range(count):
        kind,flags,offset,address,_,size,_,_ = struct.unpack_from("<IIQQQQQQ",elf,phoff+index*56)
        if kind==1 and flags&1 and address<=START and END<=address+size:
            file_offset = offset+START-address
            if elf[file_offset:file_offset+END-START] != blob:
                raise ValueError("Generated original.bin differs from original file-backed function bytes")
            return file_offset
    raise ValueError("Selected function is not file-backed executable code")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--generated",type=Path,required=True)
    parser.add_argument("--elf",type=Path,required=True)
    parser.add_argument("--build",type=Path,required=True)
    parser.add_argument("--evidence",type=Path,required=True)
    args=parser.parse_args()
    try:
        generated=args.generated.resolve()
        build=args.build.resolve()
        evidence=args.evidence.resolve()
        if not generated.is_relative_to(ROOT/"local") and not generated.is_relative_to(ROOT/"generated"):
            raise ValueError("Generated game material must remain ignored")
        if not build.is_relative_to(ROOT/"build") or not evidence.is_relative_to(ROOT/"local"):
            raise ValueError("Build/evidence must remain in ignored build/ and local/")
        if build.exists() or evidence.exists(): raise ValueError("Choose fresh build and evidence paths")
        manifest=json.loads((generated/"slice-manifest.json").read_text())
        if (manifest["candidate"]["start"],manifest["candidate"]["end"])!=(START,END):
            raise ValueError("Runner's reviewed profile does not match selected function")
        blob=(generated/"original.bin").read_bytes()
        elf=args.elf.read_bytes()
        if hashlib.sha256(elf).hexdigest()!=manifest["elf_sha256"]: raise ValueError("ELF identity differs from generation")
        file_offset=original_correspondence(elf,blob)
        build.mkdir(parents=True)
        evidence.mkdir(parents=True)
        commands=[]
        native=build/"p3d-slice-arm64"
        oracle=build/"p3d-original-x86_64"
        runtime=ROOT/"runtime/slice"
        flags=["-std=c11","-O2","-ffp-contract=off","-fno-strict-aliasing","-Wall","-Wextra","-Werror",
               "-Wno-unused-label","-Wno-unused-const-variable","-mmacosx-version-min=11.0","-I",str(runtime),"-I",str(generated)]
        command=["xcrun","clang","-arch","arm64",*flags,str(generated/"slice.c"),
                 str(runtime/"slice_runtime.c"),str(ROOT/"platform/apple/slice_host.c"),"-o",str(native)]
        result=run(command); commands.append(command)
        (evidence/"arm64-build.log").write_text(result.stdout+result.stderr)
        assembly=build/"original.S"
        assembly.write_text('.text\n.globl _original_function\n.p2align 4\n_original_function:\n.incbin '+json.dumps(str(generated/"original.bin"))+'\n')
        command=["xcrun","clang","-arch","x86_64",*flags,str(assembly),str(ROOT/"tools/oracle/oracle_bridge.S"),
                 str(ROOT/"tools/oracle/oracle_host.c"),"-o",str(oracle)]
        result=run(command); commands.append(command)
        (evidence/"oracle-build.log").write_text(result.stdout+result.stderr)
        native_arch=run(["xcrun","lipo","-archs",str(native)]).stdout.strip()
        oracle_arch=run(["xcrun","lipo","-archs",str(oracle)]).stdout.strip()
        if native_arch!="arm64" or oracle_arch!="x86_64": raise ValueError("Incorrect target architecture")
        platform=run(["xcrun","vtool","-show-build",str(native)]).stdout
        if "MACOS" not in platform: raise ValueError("Native harness is not a macOS binary")
        symbols=run(["xcrun","nm","-g",str(native)]).stdout
        if "_fn_0x7790" not in symbols: raise ValueError("Actual translated symbol missing")
        (evidence/"mach-o.txt").write_text(platform+symbols)
        cases=vectors()
        corpus="".join(" ".join(f"{value:016x}" for value in [*fields,initial])+"\n" for fields,initial in cases)
        (evidence/"fixtures.txt").write_text(corpus)
        aot=run([str(native)],input_text=corpus)
        original=run(["arch","-x86_64",str(oracle)],input_text=corpus)
        (evidence/"aot-results.txt").write_text(aot.stdout)
        (evidence/"oracle-results.txt").write_text(original.stdout)
        aot_lines=aot.stdout.splitlines(); oracle_lines=original.stdout.splitlines()
        if len(aot_lines)!=len(cases) or len(oracle_lines)!=len(cases): raise ValueError("Incomplete fixture execution")
        visited=0
        steps=set()
        for index,((fields,initial),a,b) in enumerate(zip(cases,aot_lines,oracle_lines)):
            x=a.split(); y=b.split()
            expected_value,expected_flags=mathematical_expectation(fields,initial)
            if len(x)!=7 or len(y)!=3: raise ValueError(f"Malformed result at case {index}")
            if int(x[0],16)!=int(y[0],16) or int(x[0],16)!=expected_value:
                raise ValueError(f"RAX mismatch at case {index}: AOT/original/expectation differ")
            if (int(x[1],16)&FLAGS_MASK)!=(int(y[1],16)&FLAGS_MASK) or (int(x[1],16)&FLAGS_MASK)!=expected_flags:
                raise ValueError(f"Defined RFLAGS mismatch at case {index}")
            if x[2:5]!=["1","1","1"] or y[2]!="1": raise ValueError(f"Stack/memory/register preservation failed at {index}")
            visited|=int(x[5],16); steps.add(int(x[6]))
        count=len(manifest["candidate"]["instructions"])
        if visited!=(1<<count)-1: raise ValueError("Some translated instructions were never reached")
        negatives=[]
        for option,diagnostic in (("--bad-data","out of bounds"),("--unaligned-data","unaligned"),
                                  ("--bad-return","unresolved guest return target"),("--step-limit","instruction budget")):
            result=subprocess.run([str(native),option],input=corpus.splitlines()[0]+"\n",text=True,capture_output=True)
            if result.returncode!=2 or diagnostic not in result.stderr or "guest RIP=" not in result.stderr:
                raise ValueError(f"Negative path failed for {option}: {result.returncode}/{result.stderr}")
            negatives.append({"option":option,"exit_code":result.returncode,"diagnostic":result.stderr.strip()})
        report={"milestone":"M2", "accepted":True,"scope":"one bounded function; not general translator coverage",
                "repository_revision":run(["git","rev-parse","HEAD"]).stdout.strip(),
                "commands":commands,"compiler":run(["xcrun","clang","--version"]).stdout,
                "native_arch":native_arch,"oracle_arch":oracle_arch,"oracle_execution":"installed Rosetta; statically linked original bytes",
                "guest_function_start":hex(START),"guest_function_end":hex(END),"elf_file_offset":file_offset,
                "elf_sha256":manifest["elf_sha256"],"function_sha256":hashlib.sha256(blob).hexdigest(),
                "fixture_count":len(cases),"compared_flags_mask":hex(FLAGS_MASK),"instruction_count":count,
                "visited_instruction_mask":hex(visited),"observed_step_counts":sorted(steps),
                "mathematical_expectation":"AL = any of four uint64 fields nonzero; upper RAX preserved; final CMP flags",
                "negative_paths":negatives,"native_sha256":hashlib.sha256(native.read_bytes()).hexdigest(),
                "oracle_sha256":hashlib.sha256(oracle.read_bytes()).hexdigest()}
        (evidence/"results.json").write_text(json.dumps(report,indent=2)+"\n")
        print(f"M2 PASS: {len(cases)} ARM64 AOT fixtures match original AMD64 and mathematical expectations")
        print(f"All {count} instructions reached; steps {sorted(steps)}; four explicit negative paths passed")
        print(f"Evidence: {evidence}")
        return 0
    except (ValueError,OSError,KeyError,RuntimeError) as error:
        print(f"M2 not reached: {error}",file=sys.stderr)
        return 2


if __name__=="__main__": raise SystemExit(main())
