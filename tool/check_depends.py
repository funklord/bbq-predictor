#!/usr/bin/env python3
"""Refuse a generated Makefile whose dependencies lie outside this tree.

qmake looks for an included header along INCLUDEPATH and, for a project
built in a subdirectory, tries a path one level too high first: from
build/, ../../qtty rather than ../qtty. Nobody without a checkout of qtty
beside this one sees that, since the wrong path does not exist there.
With one, the objects watched that checkout's headers and moving the
submodule's pin recompiled none of them (project.md sec 4.4.4). Found in
raidcfgd, whose tool this is.

    tool/check_depends.py build/Makefile ...
"""
import os
import re
import sys

# A relative prerequisite with a source's or a header's name.
NAMED = re.compile(r"(?<![\w/$(])(\.\./[^\s\\:]+\.(?:hpp|h|cpp|c))\b")


def outside(makefile, root):
	"""How many relative files `makefile` names, and those not under root."""
	here = os.path.dirname(os.path.abspath(makefile))
	with open(makefile, encoding="utf-8") as f:
		named = set(NAMED.findall(f.read()))
	paths = {os.path.normpath(os.path.join(here, one)) for one in named}
	return len(paths), sorted(p for p in paths if not p.startswith(root + "/"))


def main():
	root = os.getcwd()
	if len(sys.argv) < 2:
		print("check_depends: no Makefile named, so nothing was checked")
		return 2
	failed = False
	for makefile in sys.argv[1:]:
		count, wrong = outside(makefile, root)
		if count < 20:
			print(f"check_depends: {makefile} names {count} files; that is "
			      "not a build this check knows how to read")
			failed = True
		for one in wrong:
			print(f"check_depends: {makefile} watches {one}, outside this tree")
			failed = True
		if not failed:
			print(f"check_depends: {makefile}: {count} files, all in this tree")
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(main())
