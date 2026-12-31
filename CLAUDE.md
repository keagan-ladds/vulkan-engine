# vulkan-engine

Start with `docs/04-agent-handoff.md` (build, run, the work loop, the checks)
and `docs/03-conventions.md` (code conventions and recipes).

Every change:
- Builds warning-free (GCC and Clang) and passes `python3 tools/check_layering.py`.
- Documents every public declaration it adds or changes in a header: `///`
  above it or `///<` after a member, saying what it does in the caller's
  terms, with units, ranges, special values and `@param` for any parameter
  whose name isn't self-explanatory. `python3 tools/check_docs.py --changed`
  must report 0 undocumented declarations.
- Passes `python3 tools/test.py` (the testbed tests the change touches,
  in minutes; `--tier 2` runs everything before a merge).
- Is exercised by a test: a testbed test for an engine feature, a check in
  `tools/test_editor.py` for the editor (docs/04-agent-handoff.md, "Testing";
  the demo game in `sandbox/` has no tests), and keeps the docs (`docs/*.md`, `CHANGELOG.md`) current.
