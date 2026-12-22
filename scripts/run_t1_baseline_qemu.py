"""Build run26 CPU/runtime with periodic CROSS and bounded QEMU milestone/liveness gates."""
import argparse
import hashlib
import json
import os
import re
import signal
import shlex
import struct
import subprocess
import time
from pathlib import Path


def sha(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(4 * 1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


class Progress:
    """Conservative gates: require live block samples for STALL, successful opens for assets."""
    def __init__(self, now, require_ime=False):
        self.require_ime = require_ime
        self.blocks = self.flip = 0
        self.last_block = self.last_flip = now
        self.last_sample = None
        self.sample_seq = -1
        self.marker = None
        self.tail = ""
        self.fault = None
        self.pad_edges = []

    def consume(self, text, now):
        for sample, main, workers in re.findall(r"HOST_SAMPLE n=(\d+) slot=-?\d+ blocks_main=(\d+) blocks_workers=(\d+)", text):
            if int(sample) <= self.sample_seq:
                continue
            self.sample_seq = int(sample)
            self.last_sample = now
            total = int(main) + int(workers)
            if total > self.blocks:
                self.blocks, self.last_block = total, now
        for flip in re.findall(r"(?:SubmitFlip n=0x([0-9a-f]+)|RENDER_FLIP id=(\d+))", text):
            value = int(flip[0], 16) if flip[0] else int(flip[1])
            if value > self.flip:
                self.flip, self.last_flip = value, now
        for line in text.splitlines():
            if "PAD_SCRIPT t=" in line and "mask=0x4000" in line and line not in self.pad_edges:
                self.pad_edges.append(line)
            if self.marker is None:
                if "IME_NAME opened" in line:
                    self.marker = dict(kind="IME_OPEN", line=line[:500], seconds=now, flip=self.flip)
            if any(token in line for token in ("HOST_BLOCK_FAULT", "HOST_INDIRECT_UNMAPPED", "qemu: uncaught target signal")):
                self.fault = line[:500]
        combined = self.tail + text
        match = re.search(r"\[fios\]\s+FHOpenSync\s+OK\s+(\S*BIOG_HMM_[^\s]+)", combined, re.I)
        if self.marker is None and match and not self.require_ime:
            self.marker = dict(kind="CHARACTER_ASSET_OPEN_OK_NOT_VISUAL", line=match.group(0).replace("\n", " | ")[:500], seconds=now, flip=self.flip)
        self.tail = combined[-2048:] + "\n"

    def decision(self, now, stall_seconds=60):
        if self.fault:
            return "FAULT"
        if self.marker:
            return "PASS"
        # Missing/stale samples must never turn zero block counters into a fake stall.
        if self.last_sample is not None and now-self.last_sample <= 5 and now-max(self.last_block, self.last_flip) >= stall_seconds:
            return "STALL"
        return None


def monitor(proc, logfile, seconds, require_ime=False):
    start = time.monotonic()
    progress = Progress(0, require_ime)
    pending = ""
    status = None
    with logfile.open(errors="replace") as reader:
        while True:
            now = time.monotonic()-start
            pending += reader.read()
            lines = pending.split("\n")
            pending = lines.pop()
            progress.consume("\n".join(lines), now)
            status = progress.decision(now)
            if status or proc.poll() is not None or now >= seconds:
                break
            time.sleep(0.25)
    if status is None:
        status = "TIMEOUT" if now >= seconds else "EXIT_WITHOUT_MILESTONE"
    if proc.poll() is None:
        os.killpg(proc.pid, signal.SIGINT)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
    return dict(status=status, last_flip=progress.flip, last_blocks=progress.blocks,
        last_block_seconds=progress.last_block, last_flip_seconds=progress.last_flip,
        last_sample_seconds=progress.last_sample, milestone=progress.marker, fault=progress.fault,
        pad_cross_edges=progress.pad_edges, observed_seconds=now, qemu_rc=proc.returncode)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--reuse-build", type=Path, help="Reuse only this baseline build; never use variant objects")
    parser.add_argument("--seconds", type=int, default=900)
    parser.add_argument("--revision", required=True, help="Git Windows rev-parse HEAD; WSL cannot read Windows worktree gitdir")
    parser.add_argument("--spin-control-object", type=Path, help="Diagnostic ABI2 code_135 object from prepare_t1_spin_control.py")
    parser.add_argument("--spin-policy-dir", type=Path)
    parser.add_argument("--cross-period", type=int, default=40)
    parser.add_argument("--unit", choices=("run26", "abi2"), default="run26")
    parser.add_argument("--quota", type=int, choices=(1000,4096), default=4096)
    args = parser.parse_args()
    assert args.cross_period > 1
    assert 0 < args.seconds <= 900
    if args.reuse_build and args.quota != 4096:
        parser.error("quota variants require a fresh build directory")
    root = Path(__file__).resolve().parents[1]
    shared = root.parent.parent
    historical = shared / "out/wt-e1-integrated-ui-movie"
    mapfile = historical / "runtime/switch/build-runtime-lift-c42-toc-yield-integrated-ui-movie-gfx/runtime-lift-c42-toc-yield-integrated-ui-movie-gfx.map"
    cpu = [x for x in re.findall(r"^LOAD (.+)$", mapfile.read_text(), re.M) if re.search(r"code_\d+\.o$|guest_modules_synth.o$", x)]
    if args.unit == "abi2":
        historical = shared / "out/combined-hle-stall-review-v1/sources"
        pc_stage = shared / "out/jump-table-recovery/corpus-evaluation/on/link-ordered"
        mapfile = pc_stage / "final.map"
        cpu = shlex.split((pc_stage / "corpus.rsp").read_text())
        pc_manifest = json.loads((pc_stage / "linked-manifest.json").read_text())
        for obj in cpu:
            assert sha(obj) == pc_manifest["before"]["files"][obj]["sha256"], obj
    if args.spin_control_object:
        assert args.unit == "abi2"
        selected = [i for i, name in enumerate(cpu) if Path(name).name == "code_135.o"]
        assert len(selected) == 1
        cpu[selected[0]] = str(args.spin_control_object.resolve(strict=True))
    if args.spin_policy_dir:
        assert args.unit == "abi2" and not args.spin_control_object
        policy = json.loads((args.spin_policy_dir / "manifest.json").read_text())
        replacements = {r["chunk"]+".o": args.spin_policy_dir/(r["chunk"]+".o") for r in policy["files"]}
        assert all(p.exists() for p in replacements.values())
        for row in policy["files"]:
            assert sha(replacements[row["chunk"]+".o"]) == row["object_sha256"]
        cpu = [str(replacements.get(Path(p).name, p)) for p in cpu]
    assert len(cpu) == 466 and len(set(cpu)) == 466
    args.out.mkdir(parents=True, exist_ok=False)
    build = args.reuse_build or args.out / "build"
    build.mkdir(exist_ok=bool(args.reuse_build))
    result = dict(source_revision=args.revision, unit=args.unit, spin_control_object=str(args.spin_control_object) if args.spin_control_object else None,
        spin_policy_dir=str(args.spin_policy_dir), cross_period=args.cross_period, build_quota=args.quota, reused_build=str(args.reuse_build) if args.reuse_build else None, host_adapter="runtime/host at 9ca95d7; no Horizon renderer or native keyboard",
        cpu_inputs=[dict(path=p, sha256=sha(p)) for p in cpu], map=dict(path=str(mapfile), sha256=sha(mapfile)))
    command = ["make", "-j4", "all", "BUILD="+str(build), "ARTIFACT_ROOT="+str(historical), "CORPUS="+" ".join(cpu),
        "OODLE=1", "HEAP=1", "RENDER_STATS=1", "IO_HLE=1", "T1_PROGRESS=1", "EXTRA_CFLAGS=-DLIFT_YIELD_QUOTA="+str(args.quota)]
    result["build_command"] = command
    start = time.monotonic()
    with (args.out / "build.log").open("w") as log:
        done = subprocess.run(command, cwd=root / "runtime/host", stdout=log, stderr=subprocess.STDOUT)
    result["build_rc"] = done.returncode
    result["build_seconds"] = time.monotonic()-start
    if done.returncode:
        result["status"] = "BASELINE_BUILD_FAILED_NO_VARIANTS"
    else:
        if args.unit == "abi2":
            import cpu_abi
            tags = cpu_abi.require(cpu + [build / "guest_context.o", build / "guest_context_asm.o"])
            result["cpu_abi"] = dict(status="PASS", objects=len(tags), tag=cpu_abi.ABI_ID.decode())
        elf = build / "lift-host"
        result["elf_sha256"] = sha(elf)
        nm = subprocess.check_output(["aarch64-linux-gnu-nm", "-S", "--defined-only", str(elf)], text=True)
        symbol = next(line for line in nm.splitlines() if line.endswith(" lift_yield_quota"))
        address = int(symbol.split()[0], 16)
        raw = elf.read_bytes()
        phoff = struct.unpack_from("<Q", raw, 32)[0]
        size, count = struct.unpack_from("<HH", raw, 54)
        for i in range(count):
            ptype, flags, off, va, pa, filesz, memsz, align = struct.unpack_from("<IIQQQQQQ", raw, phoff+i*size)
            if ptype == 1 and va <= address < va+filesz:
                result["elf_quota"] = struct.unpack_from("<I", raw, off+address-va)[0]
                break
        assert result["elf_quota"] == args.quota
        envs = dict(ME1_ENTRY="0x80", ME1_YIELD_QUOTA=str(args.quota), ME1_HLE_LIMIT="200000000", ME1_STOP_AT_PLACEHOLDER="0",
            ME1_GUEST_IMAGE=str(shared / "out/lift/guest_image.bin"), ME1_HEAP_ALLOC="1", ME1_RENDER_STATS="1", ME1_SAMPLE_MS="1000",
            ME1_PAD_SCRIPT="+".join(f"{t}-{t+1}:0x4000" for t in range(5 if args.cross_period == 5 else 30, 901, args.cross_period)))
        command = ["qemu-aarch64-static", "-cpu", "max"]
        for key, val in envs.items():
            command += ["-E", key+"="+val]
        command += [str(elf)]
        result["qemu_command"] = command
        result["timeout_seconds"] = args.seconds
        start = time.monotonic()
        with (args.out / "qemu.log").open("w") as log:
            proc = subprocess.Popen(command, cwd=root, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
            result.update(monitor(proc, args.out / "qemu.log", args.seconds, require_ime=bool(args.spin_policy_dir)))
        result["qemu_seconds"] = time.monotonic()-start
        text = (args.out / "qemu.log").read_text(errors="replace")
        result["effective_quota_logged"] = re.findall(r"LIFT_YIELD_QUOTA (\d+)", text)
        if result["effective_quota_logged"] != [str(args.quota)]:
            result["status"] = "INVALID_EFFECTIVE_QUOTA"
    for file in ("build.log", "qemu.log"):
        if (args.out / file).exists():
            result[file] = dict(sha256=sha(args.out/file), bytes=(args.out/file).stat().st_size)
    (args.out / "result.json").write_text(json.dumps(result, indent=2)+"\n")
    print(result["status"], "build_rc", result["build_rc"], flush=True)


if __name__ == "__main__":
    main()
