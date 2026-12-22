# SPDX-FileCopyrightText: 2026 MiniHub Contributors
# SPDX-License-Identifier: Apache-2.0
"""Sphinx dependencies for generated tables, including changing scan inputs."""

from hashlib import sha256


def note_inputs(env, paths):
    """Track contents with Sphinx's normal file dependency mechanism."""
    for path in set(paths):
        env.note_dependency(path)


def _inventory(paths):
    return sha256("\0".join(sorted({str(path) for path in paths})).encode()).hexdigest()


def note_inventory(env, key, paths):
    """Track the files and remember their names, so additions invalidate too."""
    paths = tuple(paths)
    note_inputs(env, paths)
    env.metadata[env.docname][f"minihub-inputs:{key}"] = _inventory(paths)


def watch_inventory(app, key, paths):
    """Register a path enumerator before the incremental read decision."""
    def outdated(app, env, added, changed, removed):
        key_name = f"minihub-inputs:{key}"
        previous = {doc: meta[key_name] for doc, meta in env.metadata.items()
                    if key_name in meta and doc not in removed}
        if not previous:
            return []
        current = _inventory(paths(app))
        return [doc for doc, fingerprint in previous.items() if fingerprint != current]

    app.connect("env-get-outdated", outdated)


def reset_cache_on_read(app, cache):
    """Reset process-local scanner caches even when an app builds twice."""
    def reset(app, env, added, changed, removed):
        cache.clear()
        return []

    app.connect("env-get-outdated", reset, priority=100)
