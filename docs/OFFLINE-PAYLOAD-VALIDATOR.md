# Offline payload validator (experimental)

Status: experimental, offline tooling only. It is not part of the build, the installer or the release
pipeline. Nothing in this document is a vehicle compatibility or safety claim.

Files:

- `scripts/validate_payload.py`: the validator (Python standard library only).
- `scripts/test_validate_payload.py`: unit tests on synthetic fixtures.
- `installer/validation/baseline-v2026.11.28.json`: the release baseline (file list with size and SHA-256,
  ELF facts, PEM size and SHA-256 only).
- `installer/validation/policy-experimental-3file.json`: the experimental policy (see below).

## Motivation

A payload assembled by hand or by a partial build can go wrong in ways that are easy to miss:

- build outputs missing, or a stale output packaged next to new ones;
- files changed that were not supposed to change, or changed without a recorded reason;
- wrong ELF architecture, interpreter or dependencies (DT_NEEDED, RPATH/RUNPATH);
- manifest entries that map a source to the wrong target, or contain duplicates;
- unsafe archive inputs (path traversal, links, duplicate or case-colliding names, decompression bombs);
- proprietary libraries accidentally packaged, or stub-linked and compile-check artifacts shipped as if they
  were production output.

The validator checks a candidate payload against a committed baseline of the official release and against a
policy file, and produces a verdict. It is a consistency check that fails closed.

## Scope

In scope: structural and byte-level comparison of a candidate payload with the baseline, ELF header and
loader-view checks, manifest and archive safety, policy consistency, and a self-reported build record.

Out of scope: building anything, running or importing any candidate file, testing on a head unit, verifying the
authenticity of the build record, and proving vehicle compatibility or safety. The validator never extracts,
executes, imports or hands candidate files to a subprocess. ZIP members are read in memory with size, ratio and
count limits. Directory inputs never follow links.

## Modes

| Mode | Purpose | Verdict and exit codes |
|------|---------|------------------------|
| `production` (default) | Acceptance gate. Always strict: every WARN fails unless acknowledged by the policy. | `ACCEPTED` or `REJECTED`. Exit 0 accepted, 1 rejected. Requires `--release-dir`, `--release-zip` and a provenance record (D1, D9). |
| `report` | Informational per-file classification (SAME, SAME-STRIPPED, DIFFERENT, MISSING, EXTRA). | Never `ACCEPTED`. Exit 0 with no FAIL, 1 with any FAIL, 2 if the candidate is unanalysable. |
| `compile-check` | Structural checks only, for build experiments. | Always `COMPILE-CHECK ONLY - NOT ACCEPTABLE FOR PRODUCTION`. Exit 0 structural pass, 1 structural FAIL. |

Exit code 2 means a usage or input error, and 3 means an internal error (`--debug` prints the traceback).

## Inputs and usage

All paths below are relative to the repository root. The `.local/` directory is git-ignored and holds the
downloaded release (the ZIP and its extracted payload) and any candidate under test.

Verify the committed baseline against the local release copy (exit 0 when the baseline matches):

```
python -I scripts/validate_payload.py --verify-baseline .local/release/v2026.11.28/extracted/NBT-AndroidAuto-Python-2026.11.28/payload --baseline installer/validation/baseline-v2026.11.28.json --release-zip .local/release/v2026.11.28/download/NBT-AndroidAuto-Python-2026.11.28.zip
```

Check the policy file against the baseline:

```
python -I scripts/validate_payload.py --verify-policy --policy installer/validation/policy-experimental-3file.json --baseline installer/validation/baseline-v2026.11.28.json
```

Production check of a candidate directory (or ZIP) with a provenance record:

```
python -I scripts/validate_payload.py --baseline installer/validation/baseline-v2026.11.28.json --policy installer/validation/policy-experimental-3file.json --candidate .local/candidate/payload --release-dir .local/release/v2026.11.28/extracted/NBT-AndroidAuto-Python-2026.11.28/payload --release-zip .local/release/v2026.11.28/download/NBT-AndroidAuto-Python-2026.11.28.zip --provenance .local/candidate/provenance.json
```

Informational report against the release (never accepts):

```
python -I scripts/validate_payload.py --mode report --baseline installer/validation/baseline-v2026.11.28.json --candidate .local/release/v2026.11.28/extracted/NBT-AndroidAuto-Python-2026.11.28/payload --release-dir .local/release/v2026.11.28/extracted/NBT-AndroidAuto-Python-2026.11.28/payload
```

Emit a baseline from a verified official release (maintainers only). It writes a new file to `--out` and does
not change the committed baseline:

```
python -I -B scripts/validate_payload.py --emit-baseline <release-dir>/extracted/NBT-AndroidAuto-Python-2026.11.28/payload --out <out-dir>/baseline-v2026.11.28.json --release-zip <release-dir>/download/NBT-AndroidAuto-Python-2026.11.28.zip --sums-file <release-dir>/download/SHA256SUMS.txt --tag v2026.11.28 --commit 6c06f9e320107a43d0cafb19fa23b89ce36d6959 --zip-name NBT-AndroidAuto-Python-2026.11.28.zip
```

`--emit-baseline` takes the release payload directory, which must contain `manifest.json`. Required: `--out`,
`--release-zip`, `--sums-file`, `--tag`, `--commit` and `--zip-name`. The ZIP size and SHA-256, the SHA-256 of the
sums file, and the size and SHA-256 of `manifest.json` are computed from the files. The optional `--zip-size`,
`--zip-sha256`, `--sums-sha256`, `--manifest-sha256` and `--manifest-size` only assert expected values; a mismatch
refuses the emit. The release metadata must equal the pinned official anchor, otherwise the emit is refused. Exit
0 on success, 1 when refused, 2 on a usage error.

Use `--json OUT.json` to also write a machine-readable report. Always run the interpreter with `-I`.

## Check table

Each check reports FAIL, WARN or INFO. In production, any FAIL rejects and any WARN that is not listed in
`acknowledged_warnings` is treated as a FAIL.

| ID | Title | What it checks |
|----|-------|----------------|
| V01 | manifest schema | Manifest structure, required keys and source/target prefixes. |
| V02 | missing file | Every baseline file, and every manifest entry, is present on disk. |
| V03 | unexpected file | No candidate file outside the manifest (or `allowed_new_files`). |
| V04 | unexpected change | Only files in `allowed_changed` may differ from the baseline (PEM files are handled by V08). |
| V05 | manifest size/sha256 vs file bytes | Manifest size and SHA-256 match the actual bytes. |
| V06 | version string | Version matches the D7 pattern, the policy pattern, and differs from the baseline version. |
| V07 | file modes vs baseline | Manifest `mode` matches the baseline (POSIX modes on the ZIP are not trusted). |
| V08 | PEM identity | PEM files match the baseline by size and SHA-256 only (D2). |
| V09 | ELF identity | ELF32, little-endian, EM_386, System V ABI, version 1. |
| V10 | ELF e_type | Program is ET_EXEC, plugin is ET_DYN. |
| V11 | ELF interpreter | Program interpreter is the expected QNX loader path; the plugin has none. |
| V12 | runtime dependencies | DT_NEEDED and SONAME are on the allow list and equal the baseline set (D5). |
| V13 | stock or stub packaging | No unexpected `.so` or object files, no denylisted names, no known stub hashes. |
| V14 | stub/structure | `.text` present; program has a `main`; plugin has defined FUNC symbols in real sections. |
| V15 | header bounds and sanity | ELF header, program and section tables lie within the file; no overlapping PT_LOAD file ranges. |
| V16 | plugin export policy | Exactly one GLOBAL OBJECT `pluginAppInfo` of size 20 (D8); export drift versus baseline. |
| V17 | imports vs baseline | New undefined dynamic symbols versus baseline are listed (new BMW-ABI symbols warn). |
| V18 | compiler .comment | `.comment` contains the expected GCC string; FAIL in production, WARN in compile-check (D6). |
| V19 | changed file size ratio | Size of a changed file is within the policy min and max ratio (WARN). |
| V20 | directory safety | No links, reparse points, special files or case-colliding names; the file must not change during reading. |
| V21 | policy consistency | Policy keys, allowed and required change lists (D4), version pattern, and HMI and stub entries. |
| V22 | provenance record | Provenance keys, toolchain text, build commands, and no open-toolchain or compile-check tokens (D9). |
| V23 | HMI authorization and stub hashes | HMI library hashes are authorized by the policy and not stub hashes; an empty authorization list fails. |
| V24 | manifest source/target mapping | Manifest sources and targets match the baseline; no duplicate sources or targets. |
| V25 | duplicate JSON keys | Duplicate keys in any JSON input are rejected. |
| V26 | RPATH/RUNPATH | No DT_RPATH or DT_RUNPATH that is absent from the baseline. |
| V27 | ELF header/section/loader consistency | `.interp`, `.dynamic`, `.dynsym`, `.dynstr` and `.text` agree with the program headers and dynamic tags; no overlapping PT_LOAD virtual address ranges. |
| V28 | provenance binding | Provenance version suffix, source commit, release block and output hashes bind to the candidate and baseline. |
| V29 | ZIP safety | Member names, links, encryption, duplicate or case-colliding names, sizes and ratios. |
| V30 | mode separation | Production requires provenance `kind` `production-build`; a compile-check record is rejected. |
| V31 | baseline vs release and anchor | Baseline release block equals the pinned release anchor and the release directory and ZIP. |
| V32 | required change present | Every file in `require_changed` differs from the baseline (D4). |
| V33 | resource limits | File, archive, member and manifest count and size limits. |
| V34 | JSON validity | Strict UTF-8 JSON, no BOM, no NaN or Infinity, size, value-count and depth limits. |
| V35 | loader view unresolvable | Missing or broken PT_DYNAMIC, a DT_* address outside any PT_LOAD, or no DT_HASH. |
| V36 | report classification | Report mode only: SAME, SAME-STRIPPED, DIFFERENT, MISSING or EXTRA. Informational. |

## Decisions (D1-D9)

The labels D1-D9 are used in the code and tests.

- **D1**: Production requires `--release-dir` and `--release-zip`, and the baseline release block must equal the
  pinned release anchor (V31). The committed baseline JSON and the release directory are both verified.
- **D2**: For PEM files only the size and SHA-256 are recorded. PEM content is never read into output or JSON.
- **D3**: Production is always strict. Every WARN fails unless it is acknowledged in `acknowledged_warnings`,
  and the policy must set `warnings_fail_production` to `true`. `--strict` cannot relax production.
- **D4**: The changed-file set is fixed in code to `plugin/libNbtAndroidAuto.so`, `rt/nbt_knob` and
  `rt/nbt_cluster`. In production `allowed_changed` and `require_changed` must both equal this set, and all
  three must differ from the baseline (V32).
- **D5**: For each file, the DT_NEEDED set must equal the baseline set. A dropped entry is a FAIL, and a
  reordered set is a WARN (which becomes a FAIL under D3). `extra_needed` must be empty.
- **D6**: `compiler_comment_policy` is `fail` for production and `warn` for compile-check.
- **D7**: The candidate version is `2026.11.28-sleep.<7 lowercase hex>`. The `+` separator is not accepted.
- **D8**: `pluginAppInfo` is a single defined GLOBAL OBJECT of size exactly 20.
- **D9**: A provenance record is required in production. A missing record is a V22 FAIL.

## Provenance record (self-reported)

Production requires a JSON provenance record (`--provenance`). Its top-level keys must be exactly `schema`,
`kind`, `version`, `source`, `release_baseline`, `toolchain`, `build_commands`, `hmi_libraries`, `outputs`
and `optional`. The values below are obviously fake placeholders:

```json
{
  "schema": 1,
  "kind": "production-build",
  "version": "2026.11.28-sleep.0000000",
  "source": {"commit": "0000000000000000000000000000000000000000", "tree_clean": true},
  "release_baseline": {"tag": "v2026.11.28", "commit": "0000000000000000000000000000000000000000", "zip_sha256": "<64 hex placeholder>"},
  "toolchain": {"qcc_version_output": "<placeholder: qcc -V output>", "sdp_version": "6.5.0"},
  "build_commands": ["<placeholder: build command with -o target>"],
  "hmi_libraries": {"libAppFramework.A.so": "<64 hex placeholder>", "libCoreFramework.A.so": "<64 hex placeholder>"},
  "outputs": {
    "plugin/libNbtAndroidAuto.so": {"sha256": "<64 hex placeholder>", "size": 0},
    "rt/nbt_knob": {"sha256": "<64 hex placeholder>", "size": 0},
    "rt/nbt_cluster": {"sha256": "<64 hex placeholder>", "size": 0}
  },
  "optional": {}
}
```

The record is an **unsigned, self-reported record**. It is not cryptographic proof. The validator checks only
its internal consistency and its match with the candidate and the baseline (V22, V23, V28, V30). It cannot
establish who produced the record, which source or toolchain was really used, or that the build was performed
as described. The validator neither creates nor verifies signatures.

## Experimental 3-file policy

`installer/validation/policy-experimental-3file.json` is specific to the investigation tracked in issue #51.
It allows exactly three files to differ from the official v2026.11.28 release: `plugin/libNbtAndroidAuto.so`,
`rt/nbt_knob` and `rt/nbt_cluster`. `rt/nbt_hwvideo` and the release PEM files must stay byte-identical.

This policy is **not a proposed mandatory release policy**. It describes one experiment and is not wired into
any release process.

`authorized_hmi_sha256` is intentionally empty. The real hashes of the HMI libraries
(`libAppFramework.A.so`, `libCoreFramework.A.so`) are unknown to this repository. Until authorized hashes are
recorded, production acceptance fails closed with V23. This is the expected result, not a bug.

## Limitations

- Time-of-check to time-of-use: the directory reader re-checks file identity around each read (V20), but no
  test uses a real concurrent writer, and there is no `O_NOFOLLOW` equivalent on Windows.
- Platform-dependent tests are skipped where the platform cannot exercise them: on Windows, symbolic links
  without the required privilege, case-insensitive file systems, and backslash names in ZIP members; on Linux,
  the junction test is skipped.
- The forbidden-token list (`FORBIDDEN_TOOLCHAIN_TOKENS` and the build-command rule in V22) includes the target
  triplet `i486-pc-nto-qnx6.5.0`, which the official QNX 6.5.0 SDP toolchain also uses, and `stub` is matched as a
  substring of build commands. Both fail closed and may reject a legitimate official build. The list needs
  maintainer review against a real official build log.
- No official QNX build has been validated with this tool. The toolchain checks rely on text and ELF
  properties, not on a verified build environment.
- The ELF, `.comment` and provenance checks do not establish vehicle compatibility, runtime behaviour or safety.
- The validator is not integrated into the release pipeline. The build scripts and the installer are unchanged.

## How to run the tests

From the repository root:

```
python -I -B scripts/test_validate_payload.py -v
```

The tests use only synthetic fixtures in temporary directories. The real-baseline tests (`RealBaselineTests`)
run only when the local release copy exists under `.local/`, and are skipped otherwise.
