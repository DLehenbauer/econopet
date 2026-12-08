# CMake Helper Guidance

## VerilatorModels.cmake

Run the incremental Verilator build regression test immediately after any change
to `cmake/VerilatorModels.cmake`:

```sh
python3 .github/scripts/test_verilator_build.py
```

Key invariants to preserve:

- Keep `--make cmake` in `VERILATOR_ARGS` while using Verilator's `verilate()`
  CMake integration, so build-time regeneration refreshes `V<name>.cmake` and
  invalidates the build graph when `` `include `` headers or generated `.cpp`
  shards change.
- Keep `verilator_runtime` definitions and flags derived from the `verilate()`
  targets rather than hardcoded (and assume all `add_gateware_model()` targets
  share the same `verilate()` feature options).
