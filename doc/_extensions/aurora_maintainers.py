# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0

"""
Board and shield maintenance status from Aurora's ``MAINTAINERS.yml``.

The file uses the format of Zephyr's ``MAINTAINERS.yml`` and is parsed with
Zephyr's ``get_maintainer.py`` (``zephyr/scripts`` must be on ``sys.path``).
The status of a board page is taken from the areas whose ``files`` contain the
page's source file:

* ``maintained`` -> "Maintained"
* ``obsolete``   -> "Deprecated"
* anything else, or no area -> "Not actively maintained"

Set ``aurora_maintainers_file`` in ``conf.py`` to the path of the file.  Pages
that use the status are rebuilt when the file changes.
"""

import os
from pathlib import Path

from get_maintainer import Maintainers

MAINTAINED = "Maintained"
DEPRECATED = "Deprecated"
NOT_MAINTAINED = "Not actively maintained"

# Checked in this order: a page covered by several areas takes the first match.
_STATUS_LABELS = (("maintained", MAINTAINED), ("obsolete", DEPRECATED))

# (path, mtime) -> Maintainers
_cache = {}


def _maintainers(path):
    key = (path, os.path.getmtime(path))
    if key not in _cache:
        _cache.clear()
        _cache[key] = Maintainers(filename=path)
    return _cache[key]


def doc_areas(env, docname):
    """Return ``(area_index, area)`` for every area that contains ``docname``.

    ``area_index`` is the position of the area in ``MAINTAINERS.yml``.  Records
    the file as a dependency of the document being read.
    """
    path = env.config.aurora_maintainers_file
    env.note_dependency(path)
    maintainers = _maintainers(path)
    # Resolve symlinks (doc/boards -> ../boards) to get the path in the repo.
    src = Path(env.doc2path(docname)).resolve()
    # path2areas expects a path relative to the current directory.
    areas = maintainers.path2areas(os.path.relpath(src))
    order = list(maintainers.areas.values())
    return [(order.index(area), area) for area in areas]


def doc_status(env, docname=None):
    """Return the status label of the board or shield page ``docname``."""
    statuses = {area.status for _, area in doc_areas(env, docname or env.docname)}
    return next(
        (label for status, label in _STATUS_LABELS if status in statuses), NOT_MAINTAINED
    )


def doc_order(env, docname):
    """Return the position of the first area containing ``docname``, for sorting."""
    return min((index for index, _ in doc_areas(env, docname)), default=float("inf"))


def setup(app):
    app.add_config_value("aurora_maintainers_file", "", "env", types=[str])

    return {"version": "0.1", "parallel_read_safe": True, "parallel_write_safe": True}
