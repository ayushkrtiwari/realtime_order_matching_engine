# Contributing

## Requirements

- C++17 compiler
- CMake 3.21 or newer with Ninja
- PowerShell 5.1 or newer

## Development workflow

1. Create a focused branch from `master`.
2. Make the smallest complete change.
3. Run the full local check:
   ```powershell
   pwsh -File scripts/check.ps1
   ```
4. Review `git diff` and ensure generated files under `build/` are not staged.
5. Open a pull request with test evidence.

The local check configures and tests both the Debug development preset and the Release production preset. Use `-Preset dev`, `-Preset release`, or `-Clean` for targeted work.

## Code expectations

- Preserve C++17 compatibility and low-latency behavior.
- Keep public headers self-contained and include required standard headers.
- Add or update tests for behavior changes and regressions.
- Avoid adding dependencies unless they are required and documented.
- Do not commit build products, local CMake presets, IDE state, or secrets.

## Pull requests

Keep commits focused, describe the user-visible behavior, and include the exact local validation commands. CI runs the same development and release checks.

