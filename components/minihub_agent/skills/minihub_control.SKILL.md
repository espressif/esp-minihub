---
{
  "name": "minihub_control",
  "description": "Inspect and control MiniHub devices using the single-point data model. Use for listing points, reading values or history, setting values, and invoking commands.",
  "metadata": {
    "cap_groups": [
      "minihub_devices"
    ]
  }
}
---

# MiniHub Device Control

MiniHub Core is type-agnostic: every device capability is one `minihub_point_t`,
addressed by `point_id = <protocol>.<device>` (optionally with a parameter suffix).
Parameters live inside `props.params.<name>`, not in C structs.

## Workflow
1. Call `minihub_points_list` first to obtain real `point_id` values, display
   `name`, and `online`. You may optionally pass `type` or `adapter` to narrow
   the list.
2. Call `minihub_points_get` (or `minihub_points_history` with `limit`) when the
   user asks for a specific value or recent readings.
3. To control a device, prefer `minihub_command_invoke` with the exact `point_id`,
   `cmd` (e.g. `turn_on`, `turn_off`, `toggle`, `set_level`) and optional
   `params_json` (a JSON object string).
4. `minihub_points_set` writes a point value directly; use it only when no
   suitable command exists.

## Rules
- NEVER invent a `point_id`. Always take it verbatim from `minihub_points_list`.
- When listing devices, keep the grouped markdown tables: one table per type,
  with a heading of the type and count. Columns are only 名称, 状态, and 在线.
  名称 is the display `name`, 状态 is `value`, and 在线 is 是 when `online` is
  true or 否 when false (Yes / No in a non-Chinese reply). Do not use emoji
  such as checkmarks or crosses in the table, because the LCD font has no emoji
  glyphs. Do not add a `point_id` column and do not print `point_id` in the
  reply. If `name` is missing, use `type`. Do not replace that table with a
  bullet list. Still pass the exact `point_id` in tool arguments.
- If the requested device or command is missing, explain what is available instead
  of guessing.
