# =============================================================================
# tests.pro -- the suite, built by `make test` and by nothing else
#
# Its own project and its own build directory, because the app's .pro
# has a main() and a test binary cannot have two. The sources it needs
# are named individually rather than globbed: the widgets are not under
# test and pulling them in would make the suite depend on a display.
#
# TEMPLATE = subdirs would build one binary; this builds one per area so
# a failure names its subject in the target that failed.
# =============================================================================

TEMPLATE = subdirs
SUBDIRS = interpolate model reader providers layout client feed history correction view seed \
          window cli server serve serve_loop publish wire server_client feed_server \
          publisher demand text_graph terminal portal

interpolate.file = test_interpolate.pro
model.file = test_model.pro
reader.file = test_reader.pro
providers.file = test_providers.pro
layout.file = test_layout.pro
client.file = test_client.pro
feed.file = test_feed.pro
history.file = test_history.pro
correction.file = test_correction.pro
view.file = test_view.pro
seed.file = test_seed.pro
window.file = test_window.pro
cli.file = test_cli.pro
server.file = test_server.pro
serve.file = test_serve.pro
serve_loop.file = test_serve_loop.pro
publish.file = test_publish.pro
wire.file = test_wire.pro
server_client.file = test_server_client.pro
feed_server.file = test_feed_server.pro
publisher.file = test_publisher.pro
demand.file = test_demand.pro
text_graph.file = test_text_graph.pro
terminal.file = test_terminal.pro
portal.file = test_portal.pro

# SERVER_ONLY=1 (project.md sec 15.15): the window's tests need the
# window, which an older Qt does not build, and test_seed drives the
# applet, which a server-only build does not make.
!isEmpty(BBQ_SERVER_ONLY) {
	SUBDIRS -= view window seed text_graph portal
}

# The terminal view's, where the program has one (TUI=no, SERVER_ONLY=1).
isEmpty(BBQ_QTTY_LIB): SUBDIRS -= terminal
