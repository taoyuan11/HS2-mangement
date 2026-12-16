# Repository Guidelines

## Testing and Modeling Rules

- **Never open a GUI during testing.** Use headless checks. Do not run `Invoke-CppWinUiSmoke.ps1`,
  `Build-Cpp.ps1 -Run`, or `start.cmd` for verification.
- **Never use Python for modeling**, including through Blender's Python API. Use the C++ mesh tools
  in `src/HS2Manager.NativeCreation/` to create or edit geometry.

## Project Structure

`src/HS2Manager.NativeApp/` contains WinUI 3 views in `Views/` and icons in `Assets/`.
Under `src/`, `HS2Manager.NativeCore` manages cards, `HS2Manager.NativeScene` assembles scenes, and
`HS2Manager.NativeRendering` handles Direct3D 11 rendering. FBX and PhysX adapters live in `native/`.

Keep headers beside their implementations. Register new files in the relevant `CMakeLists.txt` or
`HS2Manager.NativeApp.vcxproj`. See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) for formatter setup.

## Build and Development Commands

Use Windows x64, Visual Studio 2022 with desktop C++ and CMake tools, and the Windows SDK.
Automatic dependency restoration requires Git for Windows, 7-Zip, and network access.

Run PowerShell from the repository root.

| Command | Purpose |
| --- | --- |
| `.\scripts\build\Build-Cpp.ps1 -Jobs 4` | Build native modules, run CTest, then build WinUI. |
| `.\scripts\build\Build-Cpp.ps1 -SkipUi` | Build and test native modules only. |
| `.\scripts\development\Format-Code.ps1 -Check` | Check formatting without rewriting files. |
| `.\scripts\package\Publish-Cpp.ps1` | Build, test, and package a portable ZIP under `artifacts/release/`. |

## Coding Style and Naming

Follow `.editorconfig`. Use four spaces, a 120-column target, and Allman braces in C++20.
Use PascalCase for types and functions, such as `GameSearchLocation` and `FindGameDirectory`.
Write comments and docstrings in Chinese to explain constraints and compatibility decisions.
Save PowerShell files as UTF-8 with BOM. The formatter uses clang-format, cmake-format, Black, and
PSScriptAnalyzer. Exclude vendored code and `tests/fixtures/` baselines from formatting.

## Testing Guidelines

Add regressions under `tests/HS2Manager.Cpp*Checks/`. Name files like `GameDiscoveryChecks.cpp`.
Register executables with CMake's `add_test()`. No minimum coverage percentage is specified.

For UI changes, test the underlying logic in `tests/HS2Manager.CppUiChecks/` without launching the app.
Tests must clean up their child processes even on failure or cancellation.

For release scripts, run `python -m unittest discover -s tests/release -p 'test_*.py'`.

## Commits and Pull Requests

Release commits follow `chore(release): vX.Y.Z`. Other subjects vary. Prefer a short, descriptive
summary such as `Fix preview worker shutdown`.

Describe behavior changes, link related issues, and list checks run in each PR.
Flag anything you could not verify headlessly.
