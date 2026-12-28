## Summary

- What changed and why?

## Related issues

- Closes #

## Verification checklist

- [ ] Release build succeeds with zero new warnings (`-Wall -Wextra` on GCC/Clang, `/W4 /utf-8 /permissive-` on MSVC).
- [ ] All 6 CTest suites pass: `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure --parallel -V` (`CoreTests`, `PlayerTests`, `LiveTests`, `ExportTests`, `WebTests`, `QmlSmokeTests`).
- [ ] ASan + UBSan passes if C++ memory/concurrency code changed (`-DLIBRECONNECT_ENABLE_SANITIZERS=ON`).
- [ ] `qmllint -I build qml/*.qml` passes if any QML file changed (unversioned imports, `qsTr()`, RTL/BiDi safety, Qt 6.4 compatibility).
- [ ] Accessibility audit passes (`python3 cmake/check_qml_a11y.py qml`) and new interactive controls support keyboard navigation, focus rings, and translated `Accessible.name`.
- [ ] `bash -n install.sh && shellcheck -S warning install.sh` passes if `install.sh` changed.
- [ ] Offscreen 3-second smoke launch exits cleanly (`0` or `124`) with no `TypeError`, `ReferenceError`, or `Binding loop`.
- [ ] New regression tests live in the matching suite among the 6 CTest targets and isolate `QStandardPaths`/`QSettings`.
- [ ] Documentation (`AGENTS.md`, `docs/ARCHITECTURE.md`, `docs/TROUBLESHOOTING.md`) updated if invariants, module layout, or user-facing behavior changed.
