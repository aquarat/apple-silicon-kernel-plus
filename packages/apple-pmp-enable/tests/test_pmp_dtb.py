# SPDX-License-Identifier: GPL-2.0-only
"""Tests of pmp-dtb with the real device trees of this project's 7.3.4
plus5 kernel (tests/dtb/, xz-compressed copies of
/usr/lib/modules/7.3.4-900.asahiwip.plus5.fc44.aarch64+16k/dtb/apple/, and
-DAPPLE_USE_PMP builds of the same source as *.flag.dtb; docs/pmp-enable.md).

  python3 -m unittest discover -s tests -v      (from packages/apple-pmp-enable)

Needs dtc's fdtget/fdtput and gzip.
"""
import gzip
import hashlib
import importlib.machinery
import importlib.util
import lzma
import os
import shutil
import struct
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PKG = os.path.dirname(HERE)
TOOL = os.path.join(PKG, "pmp-dtb")
VALIDATED = os.path.join(PKG, "validated.txt")
CANDIDATES = os.path.join(PKG, "candidates.txt")
KREL = "7.3.4-900.asahiwip.plus5.fc44.aarch64+16k"
KREL737 = "7.3.7-900.asahiwip.plus2.fc44.aarch64+16k"

# The patched trees that booted with the PMP: the M1 Pro's committed boot.bin
# and the M1 Max's trial boot.bin hold exactly these bytes.
BOOTED = {
    "t6000-j314s": "ce773eacc15fd7fca39e7b369d04c43e44ac151633d6e7de7637840b7b7dae38",
    "t6001-j314c": "a0d9073936930d7214a33af5f8fae7e2faecc23660b37743158c7229572092b8",
}
STOCK = {
    "t6000-j314s": "0d9caf93c1bdff3ffa93aee094ad794bf8d77694dec1fb08fa2f110f7139a1b5",
    "t6001-j314c": "4662c27d3122ca5470fc06798d6c6da5dbf8b01ef9c79adb59ff65ca99062bb9",
}

loader = importlib.machinery.SourceFileLoader("pmp_dtb", TOOL)
pmp_dtb = importlib.util.module_from_spec(importlib.util.spec_from_loader("pmp_dtb", loader))
loader.exec_module(pmp_dtb)


# 7.3.7 (tests/dtb-7.3.7/): candidate trees, never booted with the PMP. The
# patched digests are what `patch` must produce from them (candidates.txt).
STOCK737 = {
    "t6000-j314s": "011b5b3d4baa950cf76113515236d9640273939291276b59630bef6385b67e1a",
    "t6001-j314c": "3c25cc934c0100d7317c3bf6be0638f3bb8bcf052d6ec3c818f52eb4c560939f",
    "t6001-j375c": "fde1280d79bf0bf89ba2555bbd1b5ae3c83773abb60a8dd5834b07f081360f18",
}
# The two-die tree: passes `check`, but is in neither list.
T6002_STOCK = "5d362aa0aa63fff5e5441615435068a0623719ad20dc7b605cd2c876548a609b"
T6002_PATCHED = "642d4104e2d4ea2423fd4fb5a10c72d6f9ee9adb35b09e595231ae9f269aa1e4"
PATCHED737 = {
    "t6000-j314s": "402614fe63db6a9399f25e3a1be4d173c84b7665955b1462540f6b0f164385f1",
    "t6001-j314c": "f2fb5e7ee28af6f03e850e1a98f646c7d47b7fd5b0969322b245e0dffb26a2ec",
    "t6001-j375c": "67c8f0854f5de1f14e0e6fc653a4a4faf87439ec139f679d081f724b90f1ec71",
}


def unpack(srcdir, tmp):
    out = {}
    for f in sorted(os.listdir(srcdir)):
        name = f[:-len(".dtb.xz")]
        dst = os.path.join(tmp, name + ".dtb")
        with lzma.open(os.path.join(srcdir, f)) as s, open(dst, "wb") as d:
            d.write(s.read())
        out[name] = dst
    return out


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def run(*args):
    return subprocess.run(["python3", "-I", TOOL, *args], capture_output=True, text=True)


def fdtput_version():
    r = subprocess.run(["dtc", "--version"], capture_output=True, text=True)
    return r.stdout.strip().split()[-1] if r.returncode == 0 else ""


class DtbTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="pmp-dtb-test.")
        cls.dtb = {}
        for f in sorted(os.listdir(os.path.join(HERE, "dtb"))):
            name = f[:-len(".dtb.xz")]
            out = os.path.join(cls.tmp, name + ".dtb")
            with lzma.open(os.path.join(HERE, "dtb", f)) as s, open(out, "wb") as d:
                d.write(s.read())
            cls.dtb[name] = out

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def out(self, name):
        return os.path.join(self.tmp, "out-" + name)

    def test_fixtures_are_the_validated_stock_trees(self):
        for b, s in STOCK.items():
            self.assertEqual(sha(self.dtb[b]), s, b)

    def test_patch_validated_boards(self):
        for b in ("t6000-j314s", "t6001-j314c"):
            with self.subTest(b):
                o = self.out(b + ".dtb")
                r = run("patch", "--validated", VALIDATED, "--board", b, self.dtb[b], o)
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn("/aliases/pmp = /soc/pmp@28e700000", r.stdout)
                for dev in ("dcp@", "isp@", "msr@"):
                    self.assertRegex(r.stdout, f"/soc/{dev}[0-9a-f]+: power-domains\\[0\\]")
                # 7.3 dropped the decoder's APPLE_USE_PMP block (its node is
                # video-codec@ now), and the GPU is reported while its driver
                # is bound (0037): neither moves.
                self.assertNotIn("/soc/video-codec@", r.stdout)
                self.assertNotIn("/soc/gpu@", r.stdout)
                if fdtput_version() == "1.8.1":
                    self.assertEqual(sha(o), BOOTED[b], "not the bytes that booted")
                pd = subprocess.run(["fdtget", "-t", "s", o, "/aliases", "pmp"],
                                    capture_output=True, text=True).stdout.strip()
                self.assertEqual(pd, "/soc/pmp@28e700000")

    def test_patch_matches_flag_build(self):
        for b in ("t6000-j314s", "t6001-j314c"):
            with self.subTest(b):
                r = run("check", self.dtb[b], self.dtb[b + ".flag"])
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("CHECK PASS", r.stdout)

    def test_check_fails_on_a_different_tree(self):
        r = run("check", self.dtb["t6000-j314s"], self.dtb["t6001-j314c.flag"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("CHECK FAIL", r.stdout)

    def test_refuses_unvalidated_boards(self):
        cases = {
            "t6000-j316s": "not a validated board",
            "t6001-j375c": "not a validated board",
            "t6002-j375d": "not a validated board",
            "t8112-j473": "not a validated board",
            "t8103-j274": "not a validated board",
        }
        for b, why in cases.items():
            with self.subTest(b):
                o = self.out(b + ".dtb")
                r = run("patch", "--validated", VALIDATED, self.dtb[b], o)
                self.assertEqual(r.returncode, 3, r.stdout + r.stderr)
                self.assertIn(why, r.stderr)
                self.assertFalse(os.path.exists(o))

    def test_refuses_unsupported_socs_even_unlisted(self):
        # The SoC check holds without the list too (t8112 needs more than MOVED).
        for b in ("t8112-j473", "t8103-j274"):
            with self.subTest(b):
                with self.assertRaises(pmp_dtb.Refused):
                    pmp_dtb.patch_tree(self.dtb[b], self.out(b + "-raw.dtb"))

    def test_t8112_pmp_domain_keeps_ane_sys_on(self):
        # Not a support claim (t8112 is refused above), but the precondition
        # any future t8112 row depends on: the PMP firmware faults about 80 ms
        # in when the neural engine's ane_sys domain is off. The stock tree
        # makes ane_sys the parent of the PMP's own PMGR domain, so genpd
        # keeps it on while the pmp driver is bound (pmp-t6002-t8112.md).
        dtb = self.dtb["t8112-j473"]
        pmgr = "/soc/power-management@23b700000"

        def get(node, prop, typ):
            r = subprocess.run(["fdtget", "-t", typ, dtb, node, prop],
                               capture_output=True, text=True)
            return r.stdout.strip() if r.returncode == 0 else None

        nodes = subprocess.run(["fdtget", "-l", dtb, pmgr], capture_output=True,
                               text=True, check=True).stdout.split()
        label = {n: get(f"{pmgr}/{n}", "label", "s") for n in nodes}
        phandle = {get(f"{pmgr}/{n}", "phandle", "x"): n for n in nodes}
        pmp = [n for n in nodes if label[n] == "pmp"]
        self.assertEqual(len(pmp), 1)
        parents = (get(f"{pmgr}/{pmp[0]}", "power-domains", "x") or "").split()
        self.assertIn("ane_sys", [label.get(phandle.get(p)) for p in parents])

    def test_refuses_a_changed_tree(self):
        changed = self.out("j314c-changed.dtb")
        shutil.copyfile(self.dtb["t6001-j314c"], changed)
        subprocess.run(["fdtput", "-t", "s", changed, "/", "model", "Something else"], check=True)
        r = run("patch", "--validated", VALIDATED, changed, self.out("x.dtb"))
        self.assertEqual(r.returncode, 3)
        self.assertIn("is not a validated t6001-j314c device tree", r.stderr)

    def test_refuses_the_wrong_board(self):
        r = run("patch", "--validated", VALIDATED, "--board", "t6000-j314s",
                self.dtb["t6001-j314c"], self.out("y.dtb"))
        self.assertEqual(r.returncode, 3)
        self.assertIn("is for t6001-j314c, this machine is t6000-j314s", r.stderr)

    def test_refuses_patching_twice(self):
        once = self.out("once.dtb")
        pmp_dtb.patch_tree(self.dtb["t6000-j314s"], once)
        with self.assertRaises(pmp_dtb.Refused):
            pmp_dtb.patch_tree(once, self.out("twice.dtb"))

    def test_refuses_when_the_result_differs(self):
        # A validated input whose patched digest is not the listed one.
        bad = self.out("validated-bad.txt")
        with open(VALIDATED) as f, open(bad, "w") as g:
            for line in f:
                if line.startswith("t6000-j314s"):
                    w = line.split()
                    w[3] = "0" * 64
                    line = " ".join(w) + "\n"
                g.write(line)
        o = self.out("z.dtb")
        r = run("patch", "--validated", bad, self.dtb["t6000-j314s"], o)
        self.assertEqual(r.returncode, 3)
        self.assertIn("not writing it", r.stderr)
        self.assertFalse(os.path.exists(o))

    def test_board_from_device_tree(self):
        d = os.path.join(self.tmp, "proc-dt")
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "compatible"), "wb") as f:
            f.write(b"apple,j314c\0apple,t6001\0apple,arm-platform\0")
        r = run("board", "--dt", d)
        self.assertEqual(r.stdout.strip(), "t6001-j314c")

    def test_bootbin(self):
        # m1n1 (with a stray FDT magic in it, as the real one has), the trees,
        # gzip'd U-Boot, the options: update-m1n1's layout.
        m1n1 = os.urandom(4096) + b"\xd0\x0d\xfe\xed\0\0\0\0" + os.urandom(1000)
        patched = self.out("bb-j314c.dtb")
        pmp_dtb.patch_tree(self.dtb["t6001-j314c"], patched)
        trees = [self.dtb["t6000-j314s"], patched, self.dtb["t8112-j473"]]
        bb = self.out("boot.bin")
        with open(bb, "wb") as f:
            f.write(m1n1)
            for t in trees:
                with open(t, "rb") as g:
                    f.write(g.read())
            f.write(gzip.compress(os.urandom(2000)))
            f.write(b"chosen.foo=bar\n")
        m1n1f = self.out("m1n1.bin")
        with open(m1n1f, "wb") as f:
            f.write(m1n1)
        for extra in ([], ["--m1n1", m1n1f]):
            with self.subTest(extra):
                r = run("bootbin", *extra, bb)
                self.assertEqual(r.returncode, 0, r.stderr)
                rows = [line.split() for line in r.stdout.splitlines()]
                self.assertEqual([x[0] for x in rows], ["t6000-j314s", "t6001-j314c", "t8112-j473"])
                self.assertEqual([x[2] for x in rows], ["-", "pmp", "-"])
                self.assertEqual(rows[1][1], sha(patched))

    def test_validated_list(self):
        rows = pmp_dtb.read_validated(VALIDATED)
        self.assertEqual(sorted(r["board"] for r in rows), ["t6000-j314s", "t6001-j314c"])
        for r in rows:
            self.assertEqual(r["kernel"], KREL)
            self.assertEqual(r["stock"], STOCK[r["board"]])
            self.assertEqual(len(r["patched"]), 64)


class Dtb737Test(unittest.TestCase):
    """The 7.3.7 plus2 trees: the fixup still equals the flag builds, and the
    rows of candidates.txt are these trees."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="pmp-dtb-test737.")
        cls.dtb = unpack(os.path.join(HERE, "dtb-7.3.7"), cls.tmp)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def out(self, name):
        return os.path.join(self.tmp, "out-" + name)

    def test_fixtures_are_the_candidate_stock_trees(self):
        for b, s in STOCK737.items():
            self.assertEqual(sha(self.dtb[b]), s, b)

    def test_patch_matches_flag_build(self):
        for b in STOCK737:
            with self.subTest(b):
                r = run("check", self.dtb[b], self.dtb[b + ".flag"])
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn("CHECK PASS", r.stdout)

    def test_candidates_list(self):
        rows = pmp_dtb.read_validated(CANDIDATES)
        self.assertEqual(sorted(r["board"] for r in rows), sorted(STOCK737))
        for r in rows:
            self.assertEqual(r["kernel"], KREL737)
            self.assertEqual(r["stock"], STOCK737[r["board"]])
            self.assertEqual(r["patched"], PATCHED737[r["board"]])
        # A tree is never both a candidate and validated.
        validated = {r["stock"] for r in pmp_dtb.read_validated(VALIDATED)}
        self.assertFalse(validated & {r["stock"] for r in rows})

    def test_patch_candidates(self):
        for b in STOCK737:
            with self.subTest(b):
                o = self.out(b + ".dtb")
                r = run("patch", "--validated", CANDIDATES, "--board", b, self.dtb[b], o)
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertIn("/aliases/pmp = /soc/pmp@28e700000", r.stdout)
                for dev in ("dcp@", "msr@"):
                    self.assertRegex(r.stdout, f"/soc/{dev}[0-9a-f]+: power-domains\\[0\\]")
                self.assertNotIn("/soc/video-codec@", r.stdout)
                self.assertNotIn("/soc/gpu@", r.stdout)
                # The ANE keeps its PMGR domains and, on J314c, 0074's perf report.
                self.assertNotIn("/soc/npu@", r.stdout)
                self.assertNotIn("/soc/iommu@2858", r.stdout)
                self.assertEqual(pmp_dtb.digest(o), PATCHED737[b])

    def test_validated_list_refuses_them(self):
        for b in ("t6000-j314s", "t6001-j314c"):
            with self.subTest(b):
                r = run("patch", "--validated", VALIDATED, self.dtb[b], self.out(b + "-v.dtb"))
                self.assertEqual(r.returncode, 3)
                self.assertIn(f"is not a validated {b} device tree", r.stderr)
        r = run("patch", "--validated", VALIDATED, self.dtb["t6001-j375c"], self.out("j375c-v.dtb"))
        self.assertEqual(r.returncode, 3)
        self.assertIn("not a validated board", r.stderr)

    def test_unsupported_socs_still_refused(self):
        with self.assertRaises(pmp_dtb.Refused):
            pmp_dtb.patch_tree(self.dtb["t8112-j473"], self.out("t8112-raw.dtb"))

    def test_t6002_matches_flag_build(self):
        # Two /soc nodes, one PMP on die 0. The flag build needs patch 0081.
        self.assertEqual(sha(self.dtb["t6002-j375d"]), T6002_STOCK)
        r = run("check", self.dtb["t6002-j375d"], self.dtb["t6002-j375d.flag"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("CHECK PASS", r.stdout)

    def test_t6002_moves(self):
        o = self.out("t6002-raw.dtb")
        pmp, moved = pmp_dtb.patch_tree(self.dtb["t6002-j375d"], o)
        self.assertEqual(pmp, "/soc@200000000/pmp@28e700000")
        self.assertEqual(pmp_dtb.digest(o), T6002_PATCHED)
        to = {n: e.rsplit("/", 1)[1] for n, _, e in moved}
        die1 = {n.rsplit("/", 1)[1]: e for n, e in to.items() if n.startswith("/soc@2200000000/")}
        # Die 1's second display controller shares its parent domain with the
        # disabled report@35 and report@36; its MSR scalers stay on PMGR.
        self.assertEqual(die1, {"dcp@289c00000": "report@33", "dcp@28cc00000": "report@34"})
        self.assertEqual(sum(1 for n in to if "/msr@" in n), 2)

    def test_t6002_has_room_for_m1n1(self):
        # m1n1's buffer is the tree's size plus 96 KiB, too little here without
        # the padding. Single-die trees are written as before.
        for b, pad in (("t6002-j375d", 65536), ("t6001-j375c", 0)):
            with self.subTest(b):
                o = self.out("padded.dtb")
                pmp_dtb.patch_tree(self.dtb[b], o)
                with open(o, "rb") as f:
                    buf = f.read()
                _, size, _, strings, _, _, _, _, n_strings = struct.unpack_from(">9I", buf)
                self.assertEqual(size, len(buf))
                self.assertEqual(size - strings - n_strings, pad)
                self.assertEqual(buf[size - pad:], bytes(pad))
        # and the trees after it in a stage 2 are still found
        bb = self.out("padded-boot.bin")
        pmp_dtb.patch_tree(self.dtb["t6002-j375d"], self.out("padded.dtb"))
        with open(bb, "wb") as f:
            f.write(os.urandom(4096))
            for t in (self.out("padded.dtb"), self.dtb["t8112-j473"]):
                with open(t, "rb") as g:
                    f.write(g.read())
            f.write(gzip.compress(b"u-boot"))
        r = run("bootbin", bb)
        self.assertEqual([x.split()[0] for x in r.stdout.splitlines()], ["t6002-j375d", "t8112-j473"])

    def test_t6002_is_in_neither_list(self):
        for lst in (VALIDATED, CANDIDATES):
            with self.subTest(lst):
                o = self.out("t6002-listed.dtb")
                r = run("patch", "--validated", lst, self.dtb["t6002-j375d"], o)
                self.assertEqual(r.returncode, 3, r.stdout + r.stderr)
                self.assertIn("not a validated board", r.stderr)
                self.assertFalse(os.path.exists(o))

    def test_refuses_an_ambiguous_report_entry(self):
        rep = "/soc@200000000/pmp_report@28e3c0000/report@"
        for what, entry, status in (("two enabled", "35", "okay"), ("none enabled", "34", "disabled")):
            with self.subTest(what):
                t, o = self.out("ambiguous.dtb"), self.out("ambiguous-patched.dtb")
                shutil.copyfile(self.dtb["t6002-j375d"], t)
                subprocess.run(["fdtput", "-t", "s", t, rep + entry, "status", status], check=True)
                with self.assertRaisesRegex(pmp_dtb.Refused, "cannot tell which of"):
                    pmp_dtb.patch_tree(t, o)
                self.assertIsNone(pmp_dtb.Tree(o).get("/aliases", "pmp", "s"))

    def test_refuses_a_wrong_number_of_dies(self):
        for b, compat in (("t6002-j375d", ("apple,j375c", "apple,t6001")),
                          ("t6001-j375c", ("apple,j375d", "apple,t6002"))):
            with self.subTest(b):
                t = self.out("dies.dtb")
                shutil.copyfile(self.dtb[b], t)
                subprocess.run(["fdtput", "-t", "s", t, "/", "compatible", *compat,
                                "apple,arm-platform"], check=True)
                with self.assertRaisesRegex(pmp_dtb.Refused, "/soc nodes, not what"):
                    pmp_dtb.patch_tree(t, self.out("dies-patched.dtb"))


if __name__ == "__main__":
    unittest.main()
