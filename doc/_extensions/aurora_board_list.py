# Copyright (c) 2026 Auxspace e.V.
# SPDX-License-Identifier: Apache-2.0

"""
``aurora-board-list`` directive: a toctree of board pages with a given status.

The status of each board and shield comes from Aurora's ``MAINTAINERS.yml``
(see ``aurora_maintainers``), which also feeds the "Status" field of the board
and shield pages.  Usage (reST)::

    .. aurora-board-list::
       :status: Maintained
       :path: auxspace

The directive scans the documents below ``:path:`` (relative to the current
document, default: the current document's directory) for board pages, i.e.
``<board dir>/doc/<page>``, and lists those with the requested status
("Maintained", "Deprecated" or "Not actively maintained").  Boards appear in
the order of their areas in ``MAINTAINERS.yml``.
"""

import posixpath

import aurora_maintainers
from docutils import nodes
from docutils.parsers.rst import directives
from docutils.statemachine import StringList
from sphinx.util import logging
from sphinx.util.docutils import SphinxDirective

logger = logging.getLogger(__name__)


class BoardListDirective(SphinxDirective):
    has_content = False
    option_spec = {
        "status": directives.unchanged_required,
        "path": directives.unchanged,
        "maxdepth": directives.nonnegative_int,
    }

    def run(self):
        status = self.options.get("status")
        if not status:
            logger.warning(
                "aurora-board-list needs a :status: option",
                location=(self.env.docname, self.lineno),
            )
            return []

        here = posixpath.dirname(self.env.docname)
        base = posixpath.normpath(posixpath.join(here, self.options.get("path", ".")))

        # Board pages below <base>: .../<board dir>/doc/<page>
        board_pages = [
            docname
            for docname in self.env.found_docs
            if docname.startswith(base + "/") and docname.split("/")[-2:-1] == ["doc"]
        ]
        matching = sorted(
            (
                docname
                for docname in board_pages
                if aurora_maintainers.doc_status(self.env, docname) == status
            ),
            key=lambda docname: (aurora_maintainers.doc_order(self.env, docname), docname),
        )
        if not matching:
            return []

        lines = [
            ".. toctree::",
            f"   :maxdepth: {self.options.get('maxdepth', 1)}",
            "",
            *(f"   {posixpath.relpath(docname, here)}" for docname in matching),
        ]
        # Parse into a throwaway node: the toctree directive only returns nodes.
        node = nodes.Element()
        self.state.nested_parse(
            StringList(lines, source=self.env.docname), self.content_offset, node
        )
        return node.children


def setup(app):
    app.setup_extension("aurora_maintainers")
    app.add_directive("aurora-board-list", BoardListDirective)

    return {"version": "0.1", "parallel_read_safe": True, "parallel_write_safe": True}
