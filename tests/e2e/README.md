# End-to-end tests

Essential user flows of the okapi UI, driven through KDE's
[selenium-webdriver-at-spi](https://github.com/KDE/selenium-webdriver-at-spi)
(the AT-SPI-based Appium/WebDriver stack KDE uses for its own end-to-end
tests). The tests are black-box: they find and interact with widgets through
the Linux accessibility API, never through pixel comparison.

## What is covered

1. **Startup** — the main window comes up with the sidebar (new chat button),
   composer and send button.
2. **Backend setup** — the seeded mock backend is the active backend and its
   `mock-model` was detected through a real `GET /api/tags` round-trip
   against the mock server (visible in the model picker's button text).
3. **Chat** — a message typed into the composer is sent, and the mock
   backend's reply streams back into the chat view.
4. **Reasoning model** — a message containing the word "reasoning" makes
   the mock backend answer like a reasoning-capable model: it first streams
   `thinking` content parts, then the first visible token as a typed
   content-part array, then plain string content (the wire shape observed
   from GLM reasoning models). The complete answer must appear in the chat
   and the reasoning must not leak into it.
5. **MCP setup and tool usage** — the seeded mock MCP server connects and
   offers its `echo` tool (status bar shows "MCP: 1 tool(s)"). A chat
   message with a trigger phrase makes the mock backend request the tool;
   okapi runs it against the mock MCP server, feeds the result back to the
   model, and the final answer (quoting the tool result) appears in the chat.
   This drives the complete agent loop: tool advertisement, model tool call,
   MCP execution, result feedback and the model's follow-up.
6. **Shortcut configuration** — *Settings → Shortcuts* lists the actions with
   their default shortcuts; changing "New chat" to another key updates the
   table, persists the override to `okapi.conf` (`[shortcuts]` group) and
   takes effect immediately (pressing the new key starts a new chat). The
   driver synthesizes real key events for special keys only (no modifier
   chords), so the test binds a plain special key ("End").
7. **Throughput toggle** — *Settings → General → User Interface* (the dialog
   opens on "General"; the tab button exposes a Press action) enables
   "Show throughput (t/s)". The change persists to `okapi.conf` (`[ui]`
   group) and the finished assistant message immediately shows its output
   throughput ("N t/s") next to the copy button.
8. **Office attachments** — the real file dialog attaches `das-alte-buch.odt`,
   `der-letzte-bahnhof.docx` and `Zeitungsartikel.odt` from `tests/fixtures`.
   Their chips remain visible after sending, and the mock backend verifies a
   distinctive extracted-text marker from each document.
9. **PDF attachments** — `EU AI Act.pdf` is attached through the same dialog.
   Its filename remains visible in the chat and the mock backend verifies
   that the regulation title was extracted and sent.
10. **Built-in browser tools** — *Settings → Tools → Built-in* enables
    assistant browser access and sets a download folder. The status bar shows
    the resulting eleven active tools, including the default-enabled Time and
    Follow-ups tools.
    The mock backend drives a complete open → form input → click → download →
    show sequence against a loopback page. The test verifies the final answer,
    the browser panel revealed by the explicit show tool, the persisted settings,
    and the downloaded file contents.

Popup menus (Settings… → Model backends, the model picker menu) cannot be driven with this stack:
Qt excludes `Qt::Popup` windows such as `QMenu` from the AT-SPI
application tree (`QAccessibleApplication::topLevelObjects` filters
`w->type() != Qt::Popup`), so their items never appear for the driver.
Backend setup is therefore verified through the widgets the flow
populates rather than through the menu.

## Mock backend

[`mock_ollama.py`](mock_ollama.py) is a dependency-free mock of the parts of
the Ollama API okapi uses:

- `GET /api/tags` — reports a single `mock-model`
- `POST /api/chat` — streams a fixed reply as Server-Sent Events; when the
  last user message contains the trigger words, it simulates tool calling
  ("use the tool"), a reasoning model's wire format ("reasoning": thinking
  parts, then a content-part array for the first visible token, then plain
  strings), or the built-in browser sequence ("use the browser")
- `GET /browser` and `GET /browser-file.txt` — serve the loopback browser
  fixture and download used by the built-in tool E2E flow

The test run sets `OKAPI_E2E_MOCK_BACKEND=1`, which makes okapi pre-seed a
"Mock backend" entry pointing at the mock server
(`src/main.cpp`), so no menu-driven configuration is required for the chat
test. `OKAPI_E2E_MOCK_PORT` selects the port (default 11434, Ollama's
default).

## Running locally

Prerequisites (Debian/Ubuntu package names):

```
sudo apt install at-spi2-core xvfb dbus-x11 python3-pip python3-venv \
     libpoppler-cpp-dev libarchive-dev \
     gir1.2-atspi-2.0 gir1.2-gtk-3.0 python3-gi python3-pyatspi
```

Set up the driver (it is not packaged by distributions):

```
git clone https://github.com/KDE/selenium-webdriver-at-spi.git /tmp/swa
python3 -m venv --system-site-packages .venv
. .venv/bin/activate
pip install -r /tmp/swa/requirements.txt
```

Then, from the repository root:

```
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DOKAPI_BUILD_TESTS=OFF
cmake --build build

. .venv/bin/activate
export OKAPI_E2E_APP="$PWD/build/src/okapi"
export QT_QPA_PLATFORM=xcb
python3 tests/e2e/mock_ollama.py 11434 &
(cd /tmp/swa && flask run --port 4723 --no-reload) &
python3 tests/e2e/okapi_e2e_test.py
```

Inside a desktop session nothing else is needed; on a headless machine wrap
the run in `xvfb-run -a dbus-run-session -- …` and start
`at-spi-bus-launcher --launch-immediately` plus `at-spi2-registryd` first
(this is what the CI job does; see `.github/workflows/ci.yml`).

## CI

The `e2e` job in `.github/workflows/ci.yml` runs the suite on every push to
`main` and on pull requests: it builds okapi, starts the mock backend and
mock MCP server, brings up the AT-SPI bus inside `Xvfb` + `dbus-run-session`,
serves the selenium-webdriver-at-spi WebDriver, and runs the suite through
[`run_with_report.py`](run_with_report.py).

### Test report and screenshots

Each run produces a report that is easy to review directly on GitHub:

- a **results table** (test, status, duration) and the **failure tracebacks**
  are appended to the run's *Summary* page (`$GITHUB_STEP_SUMMARY`)
- a **screenshot of the app after every test** (pass or fail), captured from
  the X display with ImageMagick `import` — the WebDriver's screenshot
  endpoint needs a KWin helper that is not built in the headless mode
- a **JUnit XML** (`results.xml`) for tooling
- everything is uploaded as the **`e2e-report` artifact** of the run:
  `report.md`, `results.xml` and `screenshots/*.png`

To generate the same report locally:

```
OKAPI_E2E_SCREENSHOT_DIR=/tmp/shots OKAPI_E2E_REPORT_MD=/tmp/report.md \
OKAPI_E2E_JUNIT_XML=/tmp/results.xml python3 tests/e2e/run_with_report.py
```
