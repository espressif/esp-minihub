---
name: minihub-athena
description: Link Athena issues to GitLab MRs and manage issue progress status. Use when creating an MR with git push options, reporting a fix on an Athena issue, replying with an MR link, or moving an issue's status from Not started to In progress.
---

# MiniHub Athena ↔ MR workflow

## Rules (always follow)

1. **Athena and the MR cite each other with full URLs.** Both directions are required on every fix that has an Athena issue. Do this every time — no bare `!NN`, no bare weblink id.
   - **Athena comment** (required after the MR exists): put the complete MR URL in the comment **`name`** as a BlockNote **`link`** (not plain text in `description` — the UI truncates long description text and does not make it clickable). Href and visible text must both be the full URL:
     `https://gitlab.espressif.cn:6688/ae_group/minihub/esp-minihub/-/merge_requests/<NN>`
     Optional context goes in `description` (BlockNote paragraph). Do NOT use only `MR !53` / `!53`.
   - **MR description** must contain the complete Athena weblink as the first item:
     `Athena: https://athena.espressif.cn:6565/w/<id>. <what changed>`
     Do NOT use a bare node id. One issue can have more than one MR (host and plugins). Put the same Athena URL in each MR, and list every MR URL in the Athena comment.
2. **Open the MR with git, not the API.** Push the branch with GitLab push options. Do not use `glab`, the GitLab REST API, or an MCP call to create or retitle the MR.

   ```bash
   git push -u origin HEAD \
     -o merge_request.create \
     -o merge_request.target=master \
     -o merge_request.title='<conventional title>' \
     -o merge_request.description='Athena: https://athena.espressif.cn:6565/w/<id>. <what changed>'
   ```

   The description is one line; the Athena URL is the first item. If Git prints `Everything up-to-date`, the options were not sent — push options ride on a ref update. Do not force-push and do not add an empty commit to force one.
3. **After push: comment on Athena with the full MR URL, then flip status.** Resolve the weblink → create a **comment** child under the issue with the complete `https://gitlab.espressif.cn:6688/.../merge_requests/<NN>` link → if status is `NOT STARTED`, set `In Progress`. Never leave an Athena issue with only a verbal "opened an MR" and no URL.

## Mechanics (athena CLI, macOS: `/opt/homebrew/bin/athena`)

Resolve a short link / weblink to get `node_id`, `project_id`, `database_path`, `is_external`:

```bash
athena resolve 'https://athena.espressif.cn:6565/w/<id>' --json
# db_path = database_path from resolve (e.g. project/proj_<uuid>.db)
```

### Reply with the full MR link (external MiniHub issues)

MiniHub weblink issues are usually **`is_external: true`**. Creating a comment **without** `db_path` can land in the personal organizer DB and never show under the issue. Prefer Python `AthenaClient.create_node(..., db_path=...)`.

**Critical:** put the MR URL in comment **`name`** as BlockNote `link` (same shape as `operating-athena/reference.md`). Plain URL in `description` is truncated in the UI and is not clickable.

```python
import asyncio, json
from uuid import UUID, uuid4
from athena.client import AthenaClient
from athena.models import NodeCreate

MR = "https://gitlab.espressif.cn:6688/ae_group/minihub/esp-minihub/-/merge_requests/<NN>"

def bn_link_name(url: str, prefix: str = "完整 MR 链接：") -> str:
    return "<!--blocknote-->" + json.dumps([{
        "id": str(uuid4()),
        "type": "paragraph",
        "props": {
            "backgroundColor": "default",
            "textColor": "default",
            "textAlignment": "left",
        },
        "content": [
            {"type": "text", "text": prefix, "styles": {}},
            {
                "type": "link",
                "href": url,
                "content": [{"type": "text", "text": url, "styles": {}}],
            },
        ],
        "children": [],
    }], ensure_ascii=False)

async def main() -> None:
    async with AthenaClient() as client:
        node = await client.create_node(
            UUID("<project_id>"),
            NodeCreate(
                name=bn_link_name(MR),
                type="comment",
                description="",  # optional short context as BlockNote if needed
                parent_node_id=UUID("<issue node_id>"),
            ),
            db_path="project/proj_<project_id>.db",
        )
        print(node.id)

asyncio.run(main())
```

Do **not** rely on CLI `create-node -d "完整 MR 链接：…"` for MR attachment — that puts the URL in `description` only.

To fix an existing truncated comment, **PUT** / `update_node` with BlockNote `name` (link) + `db_path`.

### Change status to In Progress

```bash
athena rest /api/nodes/<issue_uuid> -m PUT -d '{"status":"In Progress","schedule_data":"{\"status\":\"in_progress\"}","_db_path":"project/proj_<uuid>.db"}'
```

### Gotchas

- **External nodes need `_db_path` / `db_path`.** Without it, comments may not appear on the weblink issue (`children` stays empty).
- **Use PUT, not PATCH.** `PATCH /api/nodes/<id>` returns `405 Method Not Allowed`.
- **`_db_path` placement:** for `PUT` it goes in the **request body**. For `GET /api/nodes/tree` it goes in **query params**.
- **Nested quotes in `-d`:** escape as `\"` inside single-quoted shell strings.
- **Comment vs issue:** a comment node has `status: ""`; only the issue (task) node carries `NOT STARTED` / `In Progress`.
- Status enum values observed: `NOT STARTED`, `In Progress`, `DONE`, `ACTION DONE`.
