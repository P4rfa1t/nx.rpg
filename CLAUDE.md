# CLAUDE.md

@AGENTS.md

---

## Claude Code Working Notes

- **Language**: Follow the user's language in conversation. Use English for the main README and maintainer guidance. Maintain the linked Simplified Chinese README alongside the English one. Retain the language of other existing engineering documents unless asked to translate them.
- **Start here**: Read `docs/HANDOFF.md` for the current implementation and verification boundaries. Check the working tree before editing; other sessions may share it. Do not discard unrelated changes.
- **UI review**: Render production LVGL views with synthetic data and show the resulting screenshots before deployment. Distinguish host rendering from a real Switch capture. Do not infer permission to deploy, commit or publish from a preview request.
- **Releases**: Use neutral feature and fix descriptions in commit messages and release notes. Do not include game names or private test data. Verify the release target and both assets before calling a release complete.
- **Single Source of Truth**: Keep shared architecture rules, directory layout, and commands in `AGENTS.md`. Only place Claude-specific workflow preferences here so the two files never drift.
- **Scope Discipline**:
  - Do not clone or check in upstream core repositories (`EasyRPG/Player`, `TooTallNate/nx.js`, `mkxp-z/mkxp-z`) unless the user explicitly asks to bootstrap/build them — `third_party/` is intentionally gitignored.
  - When updating `common/schemas/*.json`, always verify JSON syntax and keep `docs/LAUNCH_PROTOCOL.md` and `sdcard/switch/nx.rpg/config/global.example.json` in sync.
  - On Windows hosts, ensure newly created `.sh` scripts keep LF line endings (`.gitattributes` enforces `eol=lf`) and executable mode (`git update-index --chmod=+x`).
- **Switch / Upstream Fact Checking**: Before writing code against upstream internals of `EasyRPG/Player`, `TooTallNate/nx.js` (note: uses **V8 + Skia GPU + WebGL2 + FFmpeg**, not QuickJS), or `mkxp-z/mkxp-z` (uses **Meson + Ruby MRI 3.1 + SDL2 + GLES2**), inspect the actual checked-out files in `third_party/` or query the upstream repo rather than relying on outdated assumptions.
- **Git & GitHub**: Remote is `origin` (`P4rfa1t/nx.rpg`, default branch `main`). Confirm before destructive git operations or changing repository visibility.
