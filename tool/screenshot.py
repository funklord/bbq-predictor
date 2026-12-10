#!/usr/bin/env python3
"""The README's pictures: `make screenshots`.

Two of them, both of the program as built and both of the weather
this makes up, under faketime, so neither shows anybody's station and the
same build draws the same picture:

- the window, rendered off screen by the program's own --shot, as PNG;
- the window in a terminal, `--tui`, run under tmux and drawn from what
  tmux says is on the screen, as SVG: text rather than pixels, sharp at
  any zoom and small in the repository.

`screenshot.py svg < capture > out.svg` does the second half alone, for a
`tmux capture-pane -e -p` taken by hand.

Stdlib only, with faketime for the clock and tmux for the terminal.
"""

import html
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "doc", "screenshot")
COLS, ROWS = 100, 30

# Saturday 2026-07-18, two in the afternoon in Stockholm.
NOW = 1784376000

# xterm's sixteen colours as most dark themes draw them, and the ground.
NAMED = ["#000000", "#cd3131", "#0dbc79", "#e5e510", "#2472c8", "#bc3fbc",
         "#11a8cd", "#e5e5e5", "#666666", "#f14c4c", "#23d18b", "#f5f543",
         "#3b8eea", "#d670d6", "#29b8db", "#ffffff"]
INK, GROUND = "#d4d4d4", "#1e1e1e"
FONT, CHAR_W, LINE_H, PAD = 14, 8.43, 16, 12


def indexed(n):
	"""One of the 256 colours."""
	if n < 16:
		return NAMED[n]
	if n >= 232:
		return "#" + "%02x" % (8 + (n - 232) * 10) * 3
	n -= 16
	return "#%02x%02x%02x" % tuple(0 if v == 0 else 55 + v * 40
	                              for v in (n // 36, n // 6 % 6, n % 6))


def colour(codes):
	"""The colour a 38 or 48 introduces, taking its numbers off `codes`."""
	kind = codes.pop(0) if codes else 0
	if kind == 5 and codes:
		return indexed(codes.pop(0))
	if kind == 2 and len(codes) >= 3:
		return "#%02x%02x%02x" % tuple(codes.pop(0) for _ in range(3))
	return None


def cells(line, state):
	"""One captured line as [(character, ink, ground, bold)]. The state
	runs on from line to line, as tmux writes it."""
	out = []
	for part in re.split(r"(\x1b\[[0-9;:]*m)", line):
		sgr = re.fullmatch(r"\x1b\[([0-9;:]*)m", part)
		if not sgr:
			ink, ground = state["ink"], state["ground"]
			if state["reverse"]:
				ink, ground = ground or GROUND, ink or INK
			part = re.sub(r"\x1b[()][0-9A-B]|[\x0e\x0f]", "", part)
			out += [(c, ink, ground, state["bold"]) for c in part]
			continue
		codes = [int(c) if c else 0 for c in re.split("[;:]", sgr[1])]
		while codes:
			code = codes.pop(0)
			if code == 0:
				state.update(ink=None, ground=None, bold=False, reverse=False)
			elif code in (1, 22):
				state["bold"] = code == 1
			elif code in (7, 27):
				state["reverse"] = code == 7
			elif code == 38:
				state["ink"] = colour(codes)
			elif code == 48:
				state["ground"] = colour(codes)
			elif code == 39:
				state["ink"] = None
			elif code == 49:
				state["ground"] = None
			elif 30 <= code <= 37 or 90 <= code <= 97:
				state["ink"] = NAMED[code - 30 if code < 90 else code - 82]
			elif 40 <= code <= 47 or 100 <= code <= 107:
				state["ground"] = NAMED[code - 40 if code < 100 else code - 92]
	return out


def svg(title, text):
	state = {"ink": None, "ground": None, "bold": False, "reverse": False}
	lines = [cells(line, state) for line in text.rstrip("\n").split("\n")]
	wide = int(max(len(line) for line in lines) * CHAR_W + 2 * PAD)
	tall = len(lines) * LINE_H + 2 * PAD
	grounds, words = [], []
	for y, line in enumerate(lines):
		x = 0
		while x < len(line):
			_, ink, ground, bold = line[x]
			end = x
			while end < len(line) and line[end][1:] == line[x][1:]:
				end += 1
			run = "".join(c for c, *_ in line[x:end])
			at = PAD + x * CHAR_W
			if ground:
				grounds.append(f'<rect x="{at:.2f}" y="{PAD + y * LINE_H}" '
				               f'width="{(end - x) * CHAR_W:.2f}" '
				               f'height="{LINE_H}" fill="{ground}"/>')
			if run.strip():
				# The width is given, so a font a little off the grid is
				# squeezed onto it rather than walking away from it.
				words.append(
				    f'<text x="{at:.2f}" y="{PAD + y * LINE_H + 13}" '
				    f'textLength="{(end - x) * CHAR_W:.2f}" '
				    f'lengthAdjust="spacingAndGlyphs" xml:space="preserve" '
				    f'fill="{ink or INK}"{" font-weight=" + chr(34) + "bold" + chr(34) if bold else ""}>'
				    f'{html.escape(run)}</text>')
			x = end
	return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{wide}" height="{tall}" '
	        f'viewBox="0 0 {wide} {tall}" role="img">\n<title>{html.escape(title)}</title>\n'
	        f'<rect width="100%" height="100%" rx="6" fill="{GROUND}"/>\n'
	        f'<g font-family="DejaVu Sans Mono, Menlo, Consolas, monospace" '
	        f'font-size="{FONT}">\n' + "\n".join(grounds + words) + "\n</g>\n</svg>\n")



def weather():
	"""A fine July day in Stockholm with a shower in the night after it, as
	a band file (src/model/band_file.cpp). Nobody measured any of it."""
	hour = 3600
	midnight = NOW - 14 * hour             # local; NOW is 14:00

	def degrees(t):
		h = (t - midnight) / hour
		return 19.5 - 6.0 * math.cos((h - 4) / 24 * 2 * math.pi) \
		       - 2.5 * math.exp(-((h - 27.0) / 3.0) ** 2)

	def rain(t):
		h = (t - midnight) / hour
		return 4.6 * math.exp(-((h - 26.5) / 1.1) ** 2) \
		       + 1.8 * math.exp(-((h - 29.5) / 0.8) ** 2)

	def row(t, step, bias=0.0, round_to=None, only_rain=False):
		warm = degrees(t) + bias
		wet = rain(t)
		wet = 0.0 if wet < 0.05 else wet
		if only_rain:
			return f"{t}\t{step}\t-\t{wet:.2f}\t-\t-"
		warm = round(warm) if round_to else round(warm, 1)
		chance = "-" if bias is None else f"{min(90, 5 + wet * 30):.0f}"
		wind = 9 + 5 * math.sin((t - midnight) / hour / 24 * 2 * math.pi)
		return f"{t}\t{step}\t{warm}\t{wet:.2f}\t{chance}\t{wind:.0f}"

	lines = ["bbq-bands 1", f"about\t{NOW}", "zone\tEurope/Stockholm"]

	def band(name, provider, start, end, step, **how):
		lines.append(f"band\t{name}\t{NOW - 120}\t{provider}")
		lines.extend(row(t, step, **how) for t in range(start, end, step))

	band("observed", "wunderground", NOW - 14 * hour, NOW, 300)
	band("current", "wunderground", NOW - 300, NOW + 300, 600)
	band("radar", "met.no", NOW, NOW + 2 * hour, 300, only_rain=True)
	band("nowcast", "wunderground", NOW, NOW + 7 * hour, 900, bias=0.8, round_to=1)
	band("hourly", "wunderground", NOW, NOW + 96 * hour, hour, bias=1.2, round_to=1)
	band("corrected", "bbq-predictor", NOW, NOW + 96 * hour, hour)
	return "\n".join(lines) + "\n"


def said(what, argv, env):
	done = subprocess.run(argv, env=env, cwd=ROOT, timeout=120,
	                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
	if done.returncode != 0:
		sys.exit(f"screenshot: {what} exited {done.returncode}:\n{done.stdout}")


def replace(name, text):
	path = os.path.join(OUT, name)
	with open(path + ".new", "w", encoding="utf-8") as out:
		out.write(text)
	os.replace(path + ".new", path)
	print(f"wrote {os.path.relpath(path, ROOT)}")


def terminal(program, bands, env, work):
	"""What --tui shows, once it has drawn the graph."""
	tmux = ["tmux", "-S", os.path.join(work, "tmux"), "-f", "/dev/null"]
	ran = {"env": env, "timeout": 30, "check": True}
	subprocess.run(tmux + ["new-session", "-d", "-x", str(COLS), "-y", str(ROWS),
	                       *clocked(program), "--tui", "text", "--load-bands", bands], **ran)
	try:
		for _ in range(60):
			time.sleep(0.5)
			text = subprocess.run(tmux + ["capture-pane", "-e", "-p"], text=True,
			                      stdout=subprocess.PIPE, **ran).stdout
			if "grill" in text and "fetched" in text:
				time.sleep(1)
				return subprocess.run(tmux + ["capture-pane", "-e", "-p"], text=True,
				                      stdout=subprocess.PIPE, **ran).stdout
		sys.exit("screenshot: --tui drew no graph in 30 s")
	finally:
		subprocess.run(tmux + ["kill-server"], env=env, timeout=30,
		               stderr=subprocess.DEVNULL)


def clocked(program):
	return ["faketime", time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(NOW)), program]


def main(program):
	for tool in ("faketime", "tmux"):
		if shutil.which(tool) is None:
			sys.exit(f"screenshot: {tool} is not installed")
	os.makedirs(OUT, exist_ok=True)
	with tempfile.TemporaryDirectory(prefix="bbq-shot-") as work:
		bands = os.path.join(work, "demo.bands")
		with open(bands, "w", encoding="utf-8") as out:
			out.write(weather())

		# Settings and an archive of its own, so nobody's are read.
		env = dict(os.environ, XDG_CONFIG_HOME=work, XDG_DATA_HOME=work,
		           TZ="Europe/Stockholm", LC_ALL="C.UTF-8", TERM="xterm-256color")
		env.pop("TMUX", None)
		os.mkdir(os.path.join(work, "bbq-predictor"))
		with open(os.path.join(work, "bbq-predictor", "bbq-predictor.ini"), "w",
		          encoding="utf-8") as out:
			out.write("[General]\ntheme=dark\n")    # else the desktop's own

		picture = os.path.join(OUT, "window.png")
		said("--shot", clocked(program) + ["--load-bands", bands, "--shot", picture + ".new.png",
		                                   "--size", "1000x560"],
		     dict(env, QT_QPA_PLATFORM="offscreen"))
		os.replace(picture + ".new.png", picture)
		print(f"wrote {os.path.relpath(picture, ROOT)}")

		replace("terminal.svg", svg("bbq-predictor --tui, in 256 colours",
		                            terminal(program, bands, env, work)))


if __name__ == "__main__":
	if sys.argv[1:] == ["svg"]:
		sys.stdout.write(svg("bbq-predictor --tui", sys.stdin.read()))
	elif len(sys.argv) == 2:
		main(os.path.abspath(sys.argv[1]))
	else:
		sys.exit("usage: screenshot.py PROGRAM | screenshot.py svg < CAPTURE")
