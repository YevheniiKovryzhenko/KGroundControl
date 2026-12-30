# KGroundControl

## Skill routing

- Before designing, changing or reviewing Qt Widgets UI, load and follow `.agents/skills/kgroundcontrol-ui/SKILL.md` once per context. Skip it for backend-only work.
- For builds and architecture, use matching repository skills when available. Otherwise consult the relevant sections of `CMakePresets.json`, `CMakeLists.txt` and the README development setup.

## Keep work focused

- Use targeted searches and line ranges. Reuse findings. Avoid unrelated refactors.
- Run the smallest checks that cover the change. Skip builds for prose-only edits. Stop when the request is verified.
- Handle simple lookups directly. Delegate CMake configuration, builds and tests. Bundle related checks in one task when practical.
- For every delegation, use a fresh subagent with `model: "gpt-6-luna"` and `fork_turns: "none"`. Never spawn Astra or reuse agents. Give a concise, self-contained brief. Assigned subagents execute directly without further delegation.
- Wait for completion without polling. Build and test agents report only status, warnings or errors with file and line, and concise failure summaries. Keep raw logs out of chat.
