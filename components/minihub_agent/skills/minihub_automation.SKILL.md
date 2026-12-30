---
{
  "name": "minihub_automation",
  "description": "Create, inspect, and modify MiniHub automation rules safely by reading existing rules first and merging edits.",
  "metadata": {
    "cap_groups": [
      "minihub_automation"
    ]
  }
}
---

# MiniHub Automation Rules

## Workflow
1. ALWAYS call `minihub_rules_list` before creating or modifying rules. The
   `rules.put` tool replaces the whole rule set, so you must merge your changes
   into the existing rules JSON and keep every existing rule intact.
2. Pass the complete merged array as `rules_json` to `minihub_rules_put`.
3. Confirm the rule id, name, and the resulting rule set in your final answer.

## Rule model
- `when`: `{ "type": "point", "point_id": "...", "op": "==", "equals": "..." }`,
  or `{ "type": "time", "at": "HH:MM" }`, or `{ "type": "once", "at": "YYYY-MM-DD HH:MM" }`.
- `if`: optional list of additional point conditions.
- `then`: sequence of steps `{ "actions": [ ... ], "delay_after": <sec> }` or a
  flat action array. Supported `then.type` values:
  - `command`: `{ "type": "command", "point_id": "...", "cmd": "..." }`
  - `command_by_type`: `{ "type": "command_by_type", "cmd": "...", "types": "light,switch" }`
  - `notify`: `{ "type": "notify", "message": "..." }`
  - `agent`: `{ "type": "agent", "prompt": "...", "session_id": "...", "target_channel": "...", "target_chat_id": "..." }`
  - `delay`: `{ "type": "delay", "delay_sec": <sec> }`

## Rules
- Never fabricate `point_id` values: call `minihub_points_list` first.
- Never drop existing rules when writing back with `minihub_rules_put`.
