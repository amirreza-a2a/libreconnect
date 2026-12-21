# LibreConnect — Agent Skills & Workflow Guide

This guide tells coding agents (`agy`) **which installed skills to load, which workflow takes precedence, and which skills to ignore** when working on **LibreConnect**. Load only the skills needed for the current phase so context stays sharp.

## 1. Workflow Precedence (Avoiding Overlapping Methodologies)

This machine has both `mattpocock/skills` and the `obra/superpowers` plugin installed. Never mix both loops in the same task:

1. **Primary Engineering Loop (Default):** Use **`mattpocock/skills`** (`investigate-first`, `diagnosing-bugs`, `grill-me`, `wayfinder`, `to-spec`, `to-tickets`, `implement-spec`, `surgical-patch`, `tdd`, `safe-refactor`, `code-review`, `verify-and-stop`).
2. **Secondary / Opt-In (`superpowers` plugin):** Only use `superpowers` (`brainstorming`, `writing-plans`, `executing-plans`) when the user explicitly requests it or when resuming an existing plan under `docs/superpowers/plans/`.
3. **Opt-In Compact Output (`caveman`):** Only activate `caveman`, `caveman-commit`, or `caveman-review` when explicitly requested by the user.

## 2. Skill Routing Matrix (Relevant Installed & Recommended Skills)

### A. Domain & Stack Skills (Load whenever touching matching files)

| Skill | Status | When to Load | Scope in LibreConnect |
| :--- | :--- | :--- | :--- |
| `cpp-pro` | Installed | Writing, optimizing, or refactoring C++20 | `src/core/`, `src/player/`, `src/live/`, `src/export/`, `src/web/`, `tests/` |
| `qt-qml` | Installed | Creating, editing, or debugging any QML UI | `qml/*.qml` (RTL/BiDi, bindings, `Loader` safety, `qsTr()`, popup clamping) |
| `qt-cmake-project` | Installed | Editing build, QML modules, resources, packaging | `CMakeLists.txt`, `packaging/`, CPack (`DEB`/`RPM`/Windows) |
| `qt-cpp-review` | Installed | Deep Qt C++ review (ownership, threading, lifetimes) | Run before committing medium/large C++ changes (fallback: `code-review` + `cpp-pro`) |
| `qt-qml-review` | Installed | Deterministic QML linting (48+ rules) & review | Run before committing QML UI changes (fallback: `code-review` + `qt-qml`) |
| `persian-writing` | Installed | Writing or editing any Persian text | `translations/libreconnect_fa.ts`, `README.fa.md`, `docs/TROUBLESHOOTING.fa.md`, Telegram/release copy |
| `humanizer` | Installed | Polishing user-facing prose | `README.md`, release notes, GitHub issue replies, docs |

### B. Investigation, Architecture & Planning (`mattpocock/skills` + MCP)

| Skill | Exact Role (Do Not Confuse Siblings) |
| :--- | :--- |
| `codebase-memory` | Graph-first symbol & call-path lookup (`codebase-memory-mcp`) before opening large files. |
| `investigate-first` | Read-only evidence gathering before proposing fixes or touching any file. |
| `diagnosing-bugs` | Isolating a specific broken behavior (audio underruns, Windows ZIPs, SSO/cookies); hands off to `improve-codebase-architecture` if no clean seam exists. |
| `improve-codebase-architecture` | **Read-only survey tool** (never edits repo code): scans recent git hotspots for shallow modules, writes a standalone HTML report in OS tmpdir, and grills you on one chosen candidate. |
| `codebase-design` | Designs a single chosen module in depth (uses design-it-twice parallel comparison). |
| `domain-modeling` | Models clean domain concepts and invariants (`LiveSessionRecorder`, `LibraryModel`, `FormatUtils`). |
| `wayfinder` | Plans and coordinates **multi-session efforts** too large to hold in one session. |
| `grill-me` / `grill-with-docs` | Stress-tests requirements, edge cases, and trade-offs before writing a spec. |
| `to-spec` -> `to-tickets` | Turns an approved design into a crisp spec and small verifiable tickets (`docs/tickets/Txx.md`). |
| `research` | Verifies external protocols/APIs (Adobe Connect, Qt 6.4–6.8, libmpv, FFmpeg) from primary docs. |

### C. Implementation, Verification & Git Safety

| Skill | When to Load |
| :--- | :--- |
| `tdd` | Bug fixes, parsers, URL builders, audio filter chains, subtitle writers, and recorders: write a failing test in the matching suite (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, or `QmlSmokeTests`) first, then implement. |
| `surgical-patch` | Hotfixes, CI fixes, and targeted bug fixes (minimal diff, zero unrelated churn). |
| `implement` / `implement-spec` | Executing an approved spec or ticket step by step without scope creep. |
| `safe-refactor` | Behavior-preserving structural refactors backed by `ctest` green checkpoints. |
| `lean-build` | Keeping scope tight on prototypes or MVPs. |
| `code-review` | Pre-commit self-review for C++ lifetimes, thread safety, Qt 6.4 vs Windows MSVC 6.8 parity, and RTL UI. |
| `verify-and-stop` | **Mandatory** before claiming completion: run build + `QT_QPA_PLATFORM=offscreen ctest` and report fresh output. |
| `git-guardrails-claude-code` | Any git branch, staging, commit, or push work (blocks destructive operations). |
| `handoff` / `claude-handoff` | Clean state handoff when pausing mid-task or switching sessions. |

## 3. Recommended End-to-End Playbooks

### Playbook 1: Bug Fix / Hotfix (Windows ZIP, Audio Underrun, University SSO)
1. **Investigate:** Load `codebase-memory` + `investigate-first` + `diagnosing-bugs`. Verify root cause from logs/code before editing.
2. **Lock with Test:** Load `tdd` and add a failing regression test in the matching suite among `CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, and `QmlSmokeTests` (`QStandardPaths::setTestModeEnabled(true)`).
3. **Patch:** Load `surgical-patch` + matching stack skill (`cpp-pro`, `qt-qml`, or `qt-cmake-project`, plus `persian-writing` if UI copy changes).
4. **Verify & Stop:** Load `verify-and-stop` and run:
   ```bash
   cmake -B build -G Ninja && cmake --build build -j"$(nproc)" && QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel -V
   ```

### Playbook 2: New Feature (Single-Session or Multi-Session)
1. **Scope & Design:** For a multi-session initiative, start with `wayfinder`. For a single-session feature, load `codebase-memory` + `grill-me` (and `codebase-design` / `domain-modeling` when designing a new module).
2. **Spec & Tickets:** Load `to-spec` -> `to-tickets` and wait for user approval before coding.
3. **Build:** Load `implement-spec` + `tdd` + stack skills (`cpp-pro`, `qt-qml`, `qt-cmake-project`, `persian-writing`).
4. **Review & Verify:** Run `qt-cpp-review` / `qt-qml-review` (if installed) or `code-review`, then `verify-and-stop`.

### Playbook 3: Architecture Survey & Refactor
1. **Survey (Read-Only):** Run `improve-codebase-architecture` to generate the HTML deepening report and pick one high-leverage module.
2. **Design & Refactor (Separate Step):** Design the seam with `codebase-design`, then execute in green steps with `safe-refactor` + `cpp-pro` / `qt-qml`.
3. **Review & Verify:** Run `code-review` -> `verify-and-stop`.

### Playbook 4: Docs, Release Notes & Packaging (`README.md`, `install.sh`, `release.yml`)
1. **Prose:** Load `persian-writing` + `humanizer` for natural Persian/English docs with zero broken links.
2. **Packaging:** Load `qt-cmake-project` for `CMakeLists.txt` / CPack / installer changes.
3. **Verify:** Run `bash -n install.sh` (if edited), run `ctest`, and double-check CI workflow syntax.

## 4. Skills to Ignore in This Repository

Do **not** load unrelated domain skills while working on LibreConnect:
- 3D / Blender / CAD: `blender-*`, `camera-cinematography`, `dolly-rotate`, `image-to-3d`, `text-to-blender`, `parametric-3d-printing`, `qwen-mm-plugins-blender`
- Video / Animation / Academic Publishing: `manim-video-producer`, `hyperframes*`, `handwritten-to-quarto`, `pdf-to-markdown`, `media-use`
- Other Domains: `3gpp-expert`, `matlab`, `setup-ts-deep-modules`, `migrate-to-shoehorn`

## 5. Golden Rules for `agy`

1. **Plan before multi-file edits:** Present a brief plan before changing multiple subsystems.
2. **Evidence before claims:** Never claim "fixed" or "passing" without fresh `cmake --build` + `ctest` output (`verify-and-stop`).
3. **Dual-platform parity:** Every change must compile cleanly on **Ubuntu 24.04 (GCC + Qt 6.4)** and **Windows x64 (MSVC 2022 + Qt 6.8)** without warnings or OS-specific path assumptions.
4. **Keep `AGENTS.md` lean:** Put enduring codebase invariants in `AGENTS.md` and keep skill-routing/workflow updates in this file.
