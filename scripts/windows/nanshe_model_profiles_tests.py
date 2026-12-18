"""Deterministic model-free private profile tests: no GGUF tensors, CUDA or network."""
from __future__ import annotations
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch

import nanshe_model_profiles as profiles


def fake_gguf(path: Path, family: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    key = b"general.architecture"
    value = family.encode("utf-8")
    with path.open("wb") as f:
        f.write(b"GGUF" + struct.pack("<IQQ", 3, 1, 1))
        f.write(struct.pack("<Q", len(key)) + key)
        f.write(struct.pack("<IQ", 8, len(value)) + value)
        f.write(bytes(64))  # model/tensor contents not used by header validation
    return path


def quote(value: str) -> str:
    return '"' + value.replace('\\', '\\\\').replace('"', '\\"') + '"'


def vccc_fixture(path: Path, g: Path, q: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # Matches VCCC9 FileStore save fields through the two model profile rows.
    rows = [
        "VCCC9", "1 0 1", "0", f'{quote("default")} {quote("")}',
        f'{quote("en")} {quote("dark")}', "1",
        f'0 0 1 {quote("Hi\nfrom VCCC saved message")}',
        f'{quote("session-1")} {quote("Session 1")} 1 1',
        f'{quote("session-2")} {quote("Session 2")} 1',
        f'0 0 2 {quote("Another message")}',
        "0",
        f'{quote("cpu")} {quote("")} {quote(str(g))} 1 {quote("")}',
        f'{quote("cpu")} {quote("")} {quote(str(q))} 1 {quote("")}',
        "tail records irrelevant to read-only profile import",
    ]
    path.write_text("\n".join(rows) + "\n", encoding="utf-8")


class ModelProfileTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="nanshe_profiles_")
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)
        self.env = {"LOCALAPPDATA": str(self.base)}
        self.granite = fake_gguf(self.base / "My GGUFs" / "Granite café.gguf", "granite")
        self.qwen = fake_gguf(self.base / "My GGUFs" / "Qwen 연구.gguf", "qwen3")

    def test_separate_saved_profiles_and_fresh_env(self):
        profiles.save_one("granite", str(self.granite), self.env)
        profiles.save_one("qwen4", str(self.qwen), self.env)
        self.assertEqual(profiles.resolve("granite", None, dict(self.env))[0], self.granite.resolve())
        self.assertEqual(profiles.resolve("qwen4", None, dict(self.env))[0], self.qwen.resolve())
        self.assertNotEqual(profiles.setting("granite", self.env), profiles.setting("qwen4", self.env))
        self.assertEqual(profiles.status(dict(self.env)), 0)
        self.assertTrue(profiles.setting("qwen4", self.env).read_bytes().endswith(b"\n"))

    def test_missing_stale_override_not_fallback(self):
        profiles.save_one("granite", str(self.granite), self.env)
        with self.assertRaises(profiles.ConfigurationError):
            profiles.resolve("qwen4", None, self.env)
        self.granite.unlink()
        with self.assertRaises(profiles.ConfigurationError):
            profiles.resolve("granite", None, self.env)
        self.granite = fake_gguf(self.granite, "granite")
        override = {**self.env, "NANSHE_GRANITE_MODEL": str(self.base / "missing.gguf")}
        with self.assertRaises(profiles.ConfigurationError):
            profiles.resolve("granite", None, override)
        self.assertEqual(profiles.resolve("granite", str(self.granite), override)[1], "command line")

    def test_mismatched_and_fake_gguf(self):
        with self.assertRaises(profiles.ConfigurationError):
            profiles.save_one("qwen4", str(self.granite), self.env)
        with self.assertRaises(profiles.ConfigurationError):
            profiles.save_one("granite", str(self.qwen), self.env)
        bad = self.base / "My GGUFs" / "fake.gguf"
        bad.write_bytes(b"GGUF" + bytes(50))
        with self.assertRaises(profiles.ConfigurationError):
            profiles.verify_model("granite", str(bad))
        with self.assertRaises(profiles.ConfigurationError):
            profiles.verify_model("granite", "FULL_GRANITE_GGUF_PATH")
        with self.assertRaises(profiles.ConfigurationError):
            profiles.verify_model("granite", str(self.base))

    def test_saved_truncated_wrong_encoding_and_multiline(self):
        profiles.save_one("qwen4", str(self.qwen), self.env)
        target = profiles.setting("qwen4", self.env)
        for malformed in (b"\xff", b"no-such-path\n", b"a\nb\n", b"\0"):
            target.write_bytes(malformed)
            with self.assertRaises(profiles.ConfigurationError):
                profiles.resolve("qwen4", None, self.env)

    def test_gguf_header_version_and_boundaries(self):
        candidate = self.base / "bad.gguf"
        for payload in (b"GGU", b"FAKE" + bytes(100), b"GGUF" + struct.pack("<IQQ", 99, 1, 1),
                        b"GGUF" + struct.pack("<IQQ", 3, 0, 1),
                        b"GGUF" + struct.pack("<IQQ", 3, 1, 999999)):
            candidate.write_bytes(payload)
            with self.assertRaises(profiles.ConfigurationError):
                profiles.verify_model("granite", str(candidate))

    def test_import_vccc_read_only_and_both_profiles(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        vccc_fixture(source, self.granite, self.qwen)
        original = source.read_bytes()
        profiles.import_vccc(self.env)
        self.assertEqual(source.read_bytes(), original)
        self.assertEqual(profiles.resolve("granite", None, self.env)[0], self.granite.resolve())
        self.assertEqual(profiles.resolve("qwen4", None, self.env)[0], self.qwen.resolve())

    def test_import_vccc_mismatch_no_partial_write(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        vccc_fixture(source, self.granite, self.granite)
        with self.assertRaises(profiles.ConfigurationError):
            profiles.import_vccc(self.env)
        self.assertFalse(profiles.setting("granite", self.env).exists())
        self.assertFalse(profiles.setting("qwen4", self.env).exists())
        vccc_fixture(source, self.granite, self.qwen)
        profiles.save_one("qwen4", str(self.qwen), self.env)
        alt = fake_gguf(self.base / "elsewhere" / "Different qwen.gguf", "qwen4")
        vccc_fixture(source, self.granite, alt)
        with self.assertRaises(profiles.ConfigurationError):
            profiles.import_vccc(self.env)
        self.assertFalse(profiles.setting("granite", self.env).exists())

    def test_import_vccc_second_write_failure_rollback(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        vccc_fixture(source, self.granite, self.qwen)
        real_write = profiles._atomic_write
        calls = []
        def fail_on_second(path, value):
            calls.append(path)
            if len(calls) == 2:
                raise profiles.ConfigurationError("simulated disk failure")
            return real_write(path, value)
        with patch.object(profiles, "_atomic_write", side_effect=fail_on_second):
            with self.assertRaises(profiles.ConfigurationError):
                profiles.import_vccc(self.env)
        self.assertFalse(profiles.setting("granite", self.env).exists())
        self.assertFalse(profiles.setting("qwen4", self.env).exists())

    def test_vccc_backslashes_and_unicode_tokens(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        windows_granite = "C:\\Users\\Developer\\My Models\\Granite café.gguf"
        windows_qwen = "D:\\AI\\Qwen\\Qwen 연구.gguf"
        vccc_fixture(source, Path(windows_granite), Path(windows_qwen))
        parsed_g, parsed_q = profiles._parse_vccc_profiles(source)
        self.assertEqual(parsed_g, windows_granite)
        self.assertEqual(parsed_q, windows_qwen)

    def test_environment_precedence_separately_per_profile(self):
        profiles.save_one("granite", str(self.granite), self.env)
        profiles.save_one("qwen4", str(self.qwen), self.env)
        alternate_granite = fake_gguf(self.base / "Different Model" / "Granite alt.gguf", "granite")
        env = {**self.env, "NANSHE_GRANITE_MODEL": str(alternate_granite)}
        self.assertEqual(profiles.resolve("granite", None, env)[0], alternate_granite.resolve())
        self.assertEqual(profiles.resolve("qwen4", None, env)[0], self.qwen.resolve())
        self.assertEqual(profiles.resolve("granite", str(self.granite), env)[0], self.granite.resolve())

    def test_import_vccc_reject_disabled_backend_without_writes(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        vccc_fixture(source, self.granite, self.qwen)
        original = source.read_bytes()
        source.write_bytes(original.replace(b'"cpu"', b'"opencl"', 1))
        with self.assertRaises(profiles.ConfigurationError):
            profiles.import_vccc(self.env)
        self.assertFalse(profiles.setting("granite", self.env).exists())
        self.assertFalse(profiles.setting("qwen4", self.env).exists())

    def test_accept_preflight_fails_before_any_native_build(self):
        # Preflight is invoked before run_accept; an unset profile must stop
        # without launching CUDA/CPU compilation or consuming a run slot.
        with patch.object(profiles, "run_accept") as launched:
            result = profiles.main(["accept"], self.env)
        self.assertEqual(result, 2)
        launched.assert_not_called()

    def test_import_vccc_invalid_schema(self):
        source = self.base / "VirtualCompanyCommandCentre" / "settings.vccc"
        source.parent.mkdir(parents=True)
        for data in ("VCCC4\n", "VCCC9\n1\n", "VCCC9\n" + "0 " * 300):
            source.write_text(data, encoding="utf-8")
            with self.assertRaises(profiles.ConfigurationError):
                profiles.import_vccc(self.env)

    def test_import_legacy_compatible_active_model_unmodified(self):
        legacy = self.base / "SalixNanshe" / "active_model.txt"
        legacy.parent.mkdir()
        legacy.write_bytes(str(self.granite).encode("utf-8"))
        original = legacy.read_bytes()
        profiles.import_legacy("granite", self.env)
        self.assertEqual(original, legacy.read_bytes())
        self.assertEqual(profiles.resolve("granite", None, self.env)[0], self.granite.resolve())
        with self.assertRaises(profiles.ConfigurationError):
            profiles.import_legacy("qwen4", self.env)

    def test_acceptance_fixed_native_order_no_model_paths_in_cmd(self):
        from types import SimpleNamespace
        root = self.base / "Repository"
        (root / "scripts" / "windows").mkdir(parents=True)
        (root / "scripts" / "windows" / "nanshe.bat").write_bytes(b"fixture")
        (root / "scripts" / "windows" / "nanshe_cuda_smoke.py").write_bytes(b"fixture")
        build = root / "out" / "win-x64-Debug-llama-cuda"
        build.mkdir(parents=True)
        (build / "nanshe-model-pipe.exe").write_bytes(b"fixture")
        (build / "nanshe-model-acceptance-client.exe").write_bytes(b"fixture")
        evidence = self.base / "Evidence"
        evidence.mkdir()
        env = {**self.env, "NANSHE_EVIDENCE_DIR": str(evidence), "NANSHE_CONFIG": "Debug"}
        launched = []
        def fake_launch(command, **kwargs):
            launched.append(command)
            return SimpleNamespace(returncode=0)
        with patch.object(profiles.subprocess, "run", side_effect=fake_launch), \
                patch.object(profiles, "cuda_runtime_env", return_value={**env, "PATH": "synthetic-cuda-bin"}):
            profiles.run_accept(self.granite, self.qwen, root, 12, env)
        self.assertEqual(len(launched), 5)
        self.assertIn("model-cuda-full", launched[0][-1])
        self.assertIn("model-full", launched[1][-1])
        for cmd in launched[:2]:
            self.assertNotIn(str(self.granite), " ".join(cmd))
            self.assertNotIn(str(self.qwen), " ".join(cmd))
        self.assertEqual([x[4] for x in launched[2:]], ["granite", "qwen4", "granite"])
        self.assertEqual([x[7] for x in launched[2:]], ["12", "12", "0"])

    def test_cuda_runtime_env_is_child_only_and_requires_dll(self):
        cuda = self.base / "Private CUDA Toolkit"
        runtime = cuda / "bin"
        runtime.mkdir(parents=True)
        env = {**self.env, "PATH": "inherited-tools"}
        with patch.object(profiles, "selected_root", return_value=("per-user setting", cuda)):
            with self.assertRaisesRegex(profiles.ConfigurationError, "cudart64_12.dll"):
                profiles.cuda_runtime_env(env)
            (runtime / "cudart64_12.dll").write_bytes(b"synthetic DLL marker, not executable")
            child = profiles.cuda_runtime_env(env)
        self.assertEqual(child["PATH"], str(runtime) + os.pathsep + "inherited-tools")
        self.assertEqual(env["PATH"], "inherited-tools")

    def test_native_build_failure_is_red_not_configuration_failure(self):
        from types import SimpleNamespace
        root = self.base / "Repository"
        (root / "scripts" / "windows").mkdir(parents=True)
        (root / "scripts" / "windows" / "nanshe.bat").write_bytes(b"fixture")
        evidence = self.base / "Evidence"
        evidence.mkdir()
        env = {**self.env, "NANSHE_EVIDENCE_DIR": str(evidence)}
        with patch.object(profiles.subprocess, "run", return_value=SimpleNamespace(returncode=17)) as call:
            with self.assertRaises(profiles.NativeGateFailure):
                profiles.run_accept(self.granite, self.qwen, root, 12, env)
        self.assertEqual(call.call_count, 1)

    def test_preflight_source_layers_cuda_and_two_models(self):
        root = self.base / "Nanshe Checkout"
        (root / "src" / "core").mkdir(parents=True)
        (root / "scripts" / "windows").mkdir(parents=True)
        for name in (root / "CMakeLists.txt", root / "src" / "core" / "InferenceWorker.cpp",
                     root / "scripts" / "windows" / "nanshe.bat"):
            name.write_text("synthetic test", encoding="utf-8")
        self.assertEqual(profiles.source_root(str(root)), root.resolve())
        for invalid in ("0", "129", "-1", "12abc", "FULL_GRANITE_GGUF_PATH"):
            with self.assertRaises(profiles.ConfigurationError):
                profiles.layer_count(invalid)
        self.assertEqual(profiles.layer_count("12"), 12)
        profiles.save_one("granite", str(self.granite), self.env)
        profiles.save_one("qwen4", str(self.qwen), self.env)
        cuda = self.base / "CUDA Toolkit"
        (cuda / "bin").mkdir(parents=True)
        with patch.object(profiles, "selected_root", return_value=("private setting", cuda)), \
                patch.object(profiles, "compiler_version", return_value=(12, 9)):
            result = profiles.preflight(None, None, str(root), "12", self.env)
            self.assertEqual(result[3], 12)
            self.assertEqual(result[0], self.granite.resolve())
        with patch.object(profiles, "selected_root", return_value=None):
            with self.assertRaises(profiles.ConfigurationError):
                profiles.preflight(None, None, str(root), "12", self.env)


    def test_cmd_child_invocation_is_argument_quoted_not_s_stripped(self):
        from types import SimpleNamespace
        root = self.base / "Nanshe Checkout With Spaces" / "研究"
        runner = root / "scripts" / "windows" / "nanshe.bat"
        runner.parent.mkdir(parents=True)
        runner.write_text("@echo off", encoding="utf-8")
        with patch.object(profiles.subprocess, "run",
                          return_value=SimpleNamespace(returncode=0)) as launch:
            profiles._run_batch(runner, "model-cuda-full", root)
        argv = launch.call_args.args[0]
        self.assertEqual(argv, ["cmd.exe", "/d", "/c", "call",
                                str(runner), "model-cuda-full"])
        self.assertNotIn("/s", argv)
        cmdline = profiles.subprocess.list2cmdline(argv)
        self.assertIn('"' + str(runner) + '"', cmdline)
        self.assertEqual(launch.call_args.kwargs["cwd"], str(root))

    def test_cmd_launcher_rejects_unsafe_checkout_and_action(self):
        root = self.base / "unsafe&checkout"
        runner = root / "scripts" / "windows" / "nanshe.bat"
        with patch.object(profiles.subprocess, "run") as spawn:
            with self.assertRaises(profiles.ConfigurationError):
                profiles._run_batch(runner, "model-cuda-full", root)
            with self.assertRaises(profiles.ConfigurationError):
                profiles._run_batch(self.base / "normal" / "nanshe.bat",
                                    "&whoami", self.base)
        spawn.assert_not_called()

    def test_native_failure_return_code_is_preserved(self):
        from types import SimpleNamespace
        root = self.base / "Valid Nanshe"
        with patch.object(profiles.subprocess, "run",
                          return_value=SimpleNamespace(returncode=17)):
            with self.assertRaisesRegex(profiles.NativeGateFailure, "exit_code=17"):
                profiles._run_batch(root / "nanshe.bat", "model-cuda-full", root)
        with patch.object(profiles, "preflight", return_value=(self.granite,self.qwen,root,12)), \
             patch.object(profiles, "run_accept", side_effect=profiles.NativeGateFailure("native RED")):
            self.assertEqual(profiles.main(["accept"], self.env), 1)

    @unittest.skipUnless(os.name == "nt", "actual cmd.exe child requires Windows")
    def test_windows_native_batch_spaced_unicode_path_and_exit(self):
        root = self.base / "Nanshe With Spaces 研究"
        runner = root / "scripts" / "windows" / "nanshe.bat"
        runner.parent.mkdir(parents=True)
        runner.write_bytes(b'@echo off\r\nif /I "%~1"=="model-cuda-full" exit /b 17\r\nexit /b 0\r\n')
        with self.assertRaisesRegex(profiles.NativeGateFailure, "exit_code=17"):
            profiles._run_batch(runner, "model-cuda-full", root)
        profiles._run_batch(runner, "model-full", root)


if __name__ == "__main__":
    unittest.main(verbosity=2)
