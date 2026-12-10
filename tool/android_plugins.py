#!/usr/bin/env python3
"""Name the Qt plugins an Android package carries (project.md sec 11.16).

    android_plugins.py SETTINGS ABI PLUGIN...

Puts "android-deploy-plugins" into SETTINGS, the JSON qmake writes for
androiddeployqt, since qmake has no variable for it. Without it every
plugin in the kit that a linked module may load is packaged, each with
the libraries IT links.

PLUGIN is a path under the kit's plugins/ with no ABI and no extension,
as in sqldrivers/libplugins_sqldrivers_qsqlite. One the kit does not
have is refused here, because androiddeployqt passes over it and the
package then fails on the phone instead. Run again it writes nothing.

Stdlib only.
"""

import json
import os
import sys

KEY = "android-deploy-plugins"


def main(settings, abi, *plugins):
	if not plugins:
		sys.exit("android-plugins: no plugin named")

	with open(settings, encoding="utf-8") as read:
		said = json.load(read)

	# Whole paths, under the kit as the settings spell it: androiddeployqt
	# looks for each from its own working directory, and finds what it is
	# called in the package by taking the kit's path off the front.
	files = []
	for plugin in plugins:
		name = f"{said['qt']}/plugins/{plugin}_{abi}.so"
		if not os.path.isfile(name):
			sys.exit(f"android-plugins: the Qt kit has no {name}")
		files.append(name)
	wanted = ";".join(files)
	if said.get(KEY) == wanted:
		return

	said[KEY] = wanted
	with open(settings + ".new", "w", encoding="utf-8") as out:
		json.dump(said, out, indent=3)
		out.write("\n")
	os.replace(settings + ".new", settings)
	print(f"android-plugins: {len(files)} Qt plugin(s) named")


if __name__ == "__main__":
	if len(sys.argv) < 4:
		sys.exit("usage: android_plugins.py SETTINGS ABI PLUGIN...")
	main(*sys.argv[1:])
