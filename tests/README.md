# Tests

- `runtime/`: fixtures and harnesses for the host runtime, the GPU stack and the build tools
  (`<area>_test.py` runs the matching `<area>_fixture.*`). Fixtures use synthetic data only.
- `tools/`: unit tests for the Python tools (`python3 -m unittest discover -s tests/tools`).

How to run everything, and what each suite needs: [docs/dev/testing.md](../docs/dev/testing.md).
