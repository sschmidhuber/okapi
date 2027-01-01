# ocapi

A desktop chat client for agentic work. It talks to local inference servers
(Ollama, llama.cpp, vLLM) and cloud APIs (OpenAI, Anthropic, Google Gemini,
Mistral AI, and any OpenAI-compatible endpoint) — locally or on remote
machines.

- C++23, Qt 6 (Widgets + Network)
- Streaming responses over Server-Sent Events
- KDE Plasma look & feel, works on GNOME and other desktops
- Free desktop standards (XDG desktop entry, SQLite storage in the XDG data dir)

## Supported backends

| Type | Protocol | Default endpoint |
|---|---|---|
| Ollama | `/api/chat`, `/api/tags` | `http://127.0.0.1:11434` |
| llama.cpp (`llama-server`) | OpenAI-compatible | `http://127.0.0.1:8080` |
| vLLM | OpenAI-compatible | `http://127.0.0.1:8000/v1` |
| OpenAI | OpenAI-compatible | `https://api.openai.com/v1` |
| Anthropic (Claude) | Messages API | `https://api.anthropic.com/v1` |
| Google Gemini | generateContent API | `https://generativelanguage.googleapis.com/v1beta` |
| Mistral AI | OpenAI-compatible | `https://api.mistral.ai/v1` |
| OpenRouter | OpenAI-compatible | `https://openrouter.ai/api/v1` |

Any OpenAI-compatible server (LM Studio, LocalAI, text-generation-webui with
the OpenAI extension, …) can be added as an "OpenAI" backend by setting its
base URL — including remote machines, e.g. `http://192.168.1.10:8000/v1`.

Default models are configured under **Settings → Models → Defaults**: the
*Default* model for new chats in the GUI (it takes precedence over the model
of the chat the new one is started from — clear it to continue with the
current chat's model instead), the *CLI default* used by the
[command line interface](#command-line-interface) when no `-m` is given, and
a *Cheap default* — a model which can be used by okapi for simple tasks
without direct user interaction (only used if set).

The main window's model picker starts with **Frequently Used**, listing up to five
backend/model pairs most frequently used across the 50 most recently active, non-deleted
chats. Ties are ordered by latest activity, and the list refreshes every time the menu opens.

## Speech-to-text (dictation)

ocapi can transcribe speech to text so chat messages can be dictated instead
of typed. Open **Tools → Speech-to-text…** to configure transcription
services — analogous to the model backend configuration:

- **Services**: OpenAI transcription API, Groq whisper models, Mistral AI
  audio transcription, and any OpenAI-compatible transcription server
  (faster-whisper-server, Speaches, LocalAI, …) — local or remote. The
  whisper.cpp server (`whisper-server`) is supported as well.
- **Live transcription**: while you speak, already-spoken words appear in
  the message input; press the microphone button in the composer to start
  and stop dictation.
- **Audio input device**: choose the microphone in the settings.
- **Test**: the settings page can send an audio file to a configured service
  to verify the connection and credentials.

## Text-to-speech (read aloud)

ocapi can speak assistant responses aloud so you do not have to read
everything. Open **Tools → Text-to-speech…** to configure speech services —
analogous to the model backend configuration — and enable **Speak assistant
responses aloud**; the 🔊 button in the chat footer toggles it per session.

- **Services**: the speech APIs of the LLM providers (OpenAI, Groq,
  Mistral AI), ElevenLabs, any OpenAI-compatible TTS server (local or
  remote), and a Piper HTTP server (`rhasspy/piper`).
- **Low latency**: text is split into sentences while it streams in; each
  completed sentence is synthesized immediately and playback starts as soon
  as the first sentence is ready — before the full response has arrived.
  Markdown and HTML markup (code blocks, links, emphasis, …) is stripped
  before speaking.
- **Audio output device**: choose the output device in the settings.
- **Test**: the settings page can synthesize a sample sentence to verify
  the connection, credentials and chosen voice.

## Built-in tools

**Settings → Tools → Built-in** lists **Files**, **Browser**, **Time**, **Follow-ups**, and **Math**.
All model-facing built-in tool schemas, parameter descriptions, and fixed prompt texts
are maintained together in [`resources/builtin-tools.json`](resources/builtin-tools.json).
The file is embedded as a Qt resource, so reviewing or changing a prompt does not
require touching the individual C++ providers.
Browser assistant access is off by default; when enabled, the selected capabilities
run without confirmation prompts and may open HTTP(S) URLs on the public web,
localhost, or private networks. The switches control page opening,
clicking, form input, downloads, tab management, and displaying the browser for
user input. Downloads go to the chosen folder.

Each chat has its own off-the-record browser profile and independent tabs. The
assistant can create, list, select, and close tabs using their stable IDs.
Page opening returns a bounded Markdown snapshot with text, links, form
controls, and CSS selectors. Operations are serialized per chat so parallel
model requests cannot mix page state or results.

Browser tools work without showing the panel. The explicit **show browser**
tool reveals the chat's browser when the assistant needs user input, such as
credentials. The **Browser** toolbar button toggles the split view for the
current chat, and switching chats restores that chat's own browser and
visibility.

The **Time** tool is enabled by default and has its own settings switch. It
returns the current local time as ISO 8601 with its UTC offset and the system
timezone. It works in both GUI and CLI mode without starting the browser.

The **Math** tools are enabled by default when libqalculate is available and have
their own settings switch. They evaluate expressions, simplify terms,
differentiate, integrate, and solve equations deterministically. They need
libqalculate at build time and its data files at runtime; when either is missing
the tools stay hidden and the settings page explains why. The Flatpak manifest builds
libqalculate and installs its matching data files below `/app/share/qalculate`. The
tools work in both GUI and CLI mode without starting the browser.

The **Follow-ups** tool is enabled by default in GUI mode. It lets the assistant
offer one to three next steps or ask one question with two to four answers.
Native Qt buttons appear above the chat input; selecting one sends its text as
a normal user message. Options show their **Ctrl + 1** to **Ctrl + 4** keyboard
shortcuts and can be dismissed with the close button. Depending on the available
width, they are arranged in up to four columns. The buttons disappear after a
selection or any sent message, and typing a free-text reply instead always
remains available. Each option, including its optional heading, is limited to
100 words.

The **Files** page provides separate **Read**, **Open**, **Write**, and **Delete** tools, all
disabled by default and available in GUI and CLI mode. Read returns JSON containing the
path and text extracted with the same engine as attachments: text and source files,
HTML, PDF, Office documents, archives, and e-mail, depending on the optional libraries
available in the build. Images bypass OCR: Read resizes them to at most 1536 pixels,
converts them to JPEG or PNG when needed, and attaches the image to the tool result for
vision-capable models while returning only metadata as text. Open uses the system
default application without reading the file or returning its contents; inside Flatpak
it uses the desktop OpenURI portal. Write creates, atomically replaces, or appends UTF-8
text files using the explicit modes `create`, `replace`, and `append`; existing binary
files are never modified. Delete moves one existing regular file from a read/write
directory to the system trash and returns its original path and, when the platform
provides one, its trash path. Inside Flatpak, Delete uses the desktop trash portal so
the file reaches the host system trash; the portal does not return a trash path.
Directories, symbolic links, missing files, and paths outside those directories are
rejected.

The **Search** tool is enabled by default and finds files and directories by name
within the granted read directories, never outside them. It runs entirely in process,
so it also works inside the Flatpak sandbox, and re-checks every match against the
read permissions so a symlink cannot escape the allowed scope. Optional filters —
type, extension, hidden files, readability, modification date or age, and depth — keep
the returned context small. Results can be sorted by `created`, `changed`, `name`, or
`size` in `asc` or `desc` order before the `maxResults` cap is applied. Creation time
uses the filesystem birth time when available and modification time otherwise.

The same page configures the global file permissions for **all** built-in tools. The
read-only directory list defaults to the user's home directory. The read/write list
defaults to Okapi's `files` directory below the XDG application data directory and the
user's Downloads directory; read/write directories are readable too. Empty lists deny
access. Paths must be absolute and are resolved canonically, including not-yet-created
write targets, so traversal, path-prefix tricks, and symbolic-link escapes cannot bypass
the allowlists. Browser downloads must also target a read/write directory, regardless
of the separately configured download folder.

The default system prompt contains `{{file_permissions}}`. This dynamic field lists
the current read and read/write directories, marks empty lists as `none`, and explains
that read/write directories are also readable while all other paths are denied. Custom
system prompt templates can use the same case-insensitive variable; GUI, CLI, and the
settings preview always substitute the current settings.

## MCP servers (Model Context Protocol)

ocapi can connect to [MCP](https://modelcontextprotocol.io) servers and make
their **tools**, **resources** and **prompts** available to the model. Open
**Tools → MCP servers…** in the sidebar to configure servers:

- **Transports**: Streamable HTTP (MCP 2025-03-26+, JSON or SSE responses),
  legacy HTTP+SSE, and **stdio** (spawn a local server process, e.g.
  `npx -y @modelcontextprotocol/server-filesystem /tmp`).
- **Connection test**: the dialog runs the MCP `initialize` handshake and
  lists the server's tools, resources and prompts with their capabilities.
- **Permissions**: per tool and per server you choose **Off** (disabled),
  **Ask** (ocapi asks before every use) or **Allow** (no confirmation). The
  server-wide default applies to tools without an override.
- **Chat integration**: when the model calls a tool, the call and its result
  are shown in the chat; ocapi then feeds the result back to the model and
  continues the conversation automatically.

### Local servers in the Flatpak build

A Flatpak sandbox only contains the runtime's filesystem, so a host program
such as `julia`, `npx` or a Python installed by the distribution does not
exist where okapi looks for it. okapi therefore starts a stdio server whose
command is not available inside the sandbox through `flatpak-spawn --host`,
which runs it on the host with its own environment and forwards stdin,
stdout, stderr and the exit status:

- Commands the runtime provides (for example its bundled `python3`) still run
  as direct children of okapi.
- A command that is not found on the host either fails with the message of
  `flatpak-spawn`; configure the program's absolute path on the host
  (`/home/<user>/.juliaup/bin/julia`) in that case, since okapi cannot know
  the host's `PATH`. The default search path used for host commands is
  `~/.local/bin`, `~/bin`, `/usr/local/bin`, `/usr/bin`, `/bin` and the
  `sbin` directories; a `PATH=…` entry in the server's environment
  variables overrides it.
- The environment variables configured for the server are part of the
  environment flatpak-spawn hands to the host process, and the server reads
  and writes the host's files.
- The manifest grants `--talk-name=org.freedesktop.Flatpak` for this, so
  builds from `packaging/flatpak/` can start host processes. A Flatpak
  installed from another manifest needs the same permission.

MCP works with any backend that supports OpenAI-style function calling
(OpenAI-compatible servers such as Ollama, llama.cpp and vLLM). The MCP
client speaks the full protocol: tools, resources (list/read/templates),
prompts (list/get), logging notifications and capability negotiation.

MCP server configurations are stored in the same SQLite database as backends
and chats.

## Topic context

Clicking the **Topic** section header opens an overview listing every topic.
**Open selected** opens its detail page, **New topic** opens the creation
dialog, and **Delete selected** removes the topic while preserving its chats
and clearing only their topic assignment.

Selecting a topic in the sidebar opens its **Topic context** page. The page
stores a shared context text, file attachments, and directories with optional
hints for the model. Context edits are saved with **Save context** and when
switching to another topic or chat. Files can be added and removed like chat
attachments; their extracted text, thumbnails, and image data are stored as
snapshots in the SQLite database. Topic data is loaded on demand, not while
the application starts. Creating a topic opens a full dialog for its name,
context, files, and directories; cancelling the dialog does not create a
database row. The page is organized into **Context**, **Files and Directories**,
and **Chats** tabs. The Chats tab lists the topic's current chats, opens the
selected chat, and starts a new chat in the topic. It is disabled in the
new-topic dialog until the topic has been created. Editors, lists, and tables
use the available height; at narrow widths, button rows and the dialog's name
field and action buttons stack vertically instead of being clipped.

Files and directories must be inside the read or read/write directories
configured under **Settings → Tools → Built-in** when they are added. Directory
entries are references rather than snapshots: their hints are editable in the
table, and their paths, readability, and current permissions are checked again
before every model call. The read-only **Permissions** column shows **Read/write**,
**Read-only**, or **No access** and updates when the configured directories
change. Revoking a directory's permission therefore removes it from subsequent
model context.

A new chat inherits the selected topic, whether the topic page or a chat in
that topic is currently selected. The **New Chat** action in a topic's context
menu explicitly starts a chat in that topic, even when another topic or chat
is selected. Merely opening the new chat still does not
create an empty database row. For every chat belonging to a topic, the topic
text, attached file contents and images, and permitted directory paths/hints
are added to the model request as hidden system context in both GUI and CLI
mode. They are not duplicated into visible chat history or persisted as
ordinary user messages. Existing topic chats opened through the CLI use the
same injection; a new CLI chat does not inherit a GUI sidebar selection.

## Attachments

Besides images (JPEG, PNG, WebP, JPEG XL, AVIF, TIFF, BMP, GIF), PDF documents,
office documents (.docx, .xlsx, .pptx MS Office and .odt, .ods, .odp
OpenDocument), archive files (.zip, .tar.gz, … — contents are extracted
per entry, with entry-count and size limits as protection against
decompression bombs), e-mail messages (.eml, .mbox) and any kind of text
file (CSV, plaintext, Markdown, JSON, logs, source code, …) can be
attached to chat messages. HTML files are converted to readable text
(script/style blocks removed, block structure preserved). PDF text is extracted with Poppler; scanned pages and image files
are recognized with Tesseract OCR; Office documents are unpacked with
libarchive and their XML text runs are read with QXmlStreamReader. Text files
are detected by content (UTF-8, printable characters) regardless of their
extension. Poppler, Tesseract, libarchive and KSyntaxHighlighting (KF6) are
optional at build time (detected via CMake config or pkg-config) — the
features are disabled gracefully when they are missing.

Attached files are rendered as thumbnail chips in the composer and in the
chat history: PDFs show a preview of their first page (rendered with
Poppler), office documents show the first-page preview embedded in the
package (docProps/thumbnail.jpeg for OOXML, Thumbnails/thumbnail.png for
ODF), and text files show an A4-shaped page with their word-wrapped,
syntax-highlighted content (per-language highlighting via
KSyntaxHighlighting when available, otherwise a built-in fallback
highlighter). Archives and e-mails show a colored icon tile with a type
badge. The thumbnails are stored alongside the message in the chat
database.

Install the dependencies, e.g. on Debian/Ubuntu:

```sh
sudo apt install libpoppler-cpp-dev libtesseract-dev tesseract-ocr-eng libarchive-dev libkf6syntaxhighlighting-dev libqalculate-dev
```

## User interface languages

Open **Settings → General → User Interface → Language** to choose the interface
language. **Auto (system)** is the default. English, German, French, Spanish,
Mandarin, Japanese, Hindi, Portuguese, Italian, Dutch, Croatian, and Turkish
are available; language changes take effect after restarting okapi. The Qt
catalogs in [`translations/`](translations/) are compiled and embedded in the
application binary.

After changing translatable source strings, update the catalogs with
`cmake --build build --target update_translations`, fill in any new entries,
and rebuild with `cmake --build build --target release_translations`.

## Building

Requirements: CMake ≥ 3.21, a C++23 compiler (GCC 13+, Clang 17+), Qt 6.5+
(Widgets, Network, LinguistTools, Test for the unit tests).

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/src/ocapi
```

Install:

```sh
cmake --install build   # or: sudo cmake --install build --prefix /usr
```

> **AI agent sandboxes** (no root, no system Qt): see
> [docs/sandbox-setup.md](docs/sandbox-setup.md) for a step-by-step guide to
> install Qt 6.8.2 and all build dependencies into a user-writable prefix.

## Packaging

Scripts to build installable packages live in [packaging/](packaging/README.md):

- **Linux**: Flatpak bundle (`packaging/flatpak/build-flatpak.sh`),
  RPM (`packaging/rpm/build-rpm.sh`), DEB (`packaging/deb/build-deb.sh`)
- **Windows**: MSIX (`packaging/windows/build-msix.ps1`), MSI via WiX
  (`packaging/windows/build-msi.ps1`), EXE installer via NSIS
  (`packaging/windows/build-exe.ps1`)

The RPM and DEB scripts build two flavours: `--distro` (installs to `/usr`,
links against the Qt packages of the distribution, ready for a distribution
repository) and `--bundled` (installs to `/opt/okapi` with a private Qt 6 and
therefore runs on any distribution, see
[packaging/README.md](packaging/README.md)).

Packages are built unsigned; see [packaging/README.md](packaging/README.md)
for how to sign them for distribution.

## Testing

Unit tests use Qt Test and live in `tests/`. They cover the core domain
models (`Message`, `ChatSession`, `BackendConfig`, `BackendRegistry`), the
backend factory, and the SSE stream parser.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

To build without tests: `cmake -B build -DOCAPI_BUILD_TESTS=OFF`.

## Usage

1. Start the app, click **Tools → Model backends…** in the sidebar.
2. Add a backend: pick a type, set the base URL (remote hosts work, e.g.
   `http://myserver:11434`) and paste an API key for cloud services.
3. Back in the main window, pick the backend and model, then chat.
   Responses stream in token by token; press **Stop** to cancel.

Backend settings, API keys and chat history are stored in an SQLite database
(`$XDG_DATA_HOME/sschmidhuber/ocapi/ocapi.sqlite`).

### Command line interface

With arguments, `okapi` runs as a command line interface instead of opening
the window. It uses the same backends, system prompt and chat database as the
GUI, so chats started on the command line show up in the sidebar and vice
versa.

Built-in tools enabled under **Settings → Tools → Built-in** are also available
to models in CLI mode. The browser runs headlessly with the same per-chat tool
settings and download folder; the tool that displays the browser panel for user
input is only offered in the GUI. MCP tools remain GUI-only.

```bash
okapi [options] <user message>   # send a message, print the answer
okapi [options] chats            # list all chats with their session IDs
okapi session <session-id>       # activate a chat (see "okapi chats")
```

A user message always continues the **last active chat** (the one with the
newest activity — in the GUI or on the CLI), unless `-n` starts a new one.
`okapi session <id>` activates a chat so the next message continues it.

Options:

| Option | Meaning |
| --- | --- |
| `-m`, `--model <model>` | Model to use (default: the CLI default model, see below) |
| `-n`, `--new` | Start a new chat instead of continuing the last active one |
| `-f`, `--format <format>` | Output format: `text`, `markdown`/`md`, `json` (default: `text`) |
| `-a`, `--attachment <path>` | Attach a file (image, PDF, office document, text, ...); may be given multiple times |

Examples:

```bash
okapi "Explain quantum computing in one sentence"   # continues the last active chat
okapi -n "What is 2+2?"                              # starts a new chat
okapi -m llama3.2 -f json "What is 2+2?"
okapi -a report.pdf -a notes.txt "Summarize these documents"
okapi chats                       # list chats: session ID, title, model, last activity
okapi models                      # list all models: backend ID, backend, model
okapi session 3f2c...             # activate that chat
okapi "And what about entanglement?"   # continues it
```

If no model is given with `-m`, the **CLI default model** from
**Settings → Models → Defaults** is used; when none is configured, `okapi`
exits with an error asking for `-m/--model` or a configured CLI default.
With `-m/--model`, `okapi` asks the enabled backends (`listModels`) which one
provides that model and uses that backend (the current chat's backend is
preferred); if no backend has the model, it exits with an error listing each
backend's models.

With the default `text` format the answer streams to stdout; `json` prints one
JSON object with `sessionId`, `messageId`, `content` and more. Reasoning
(thinking) of models is **never printed by the CLI** in any format — it is
still saved with the chat and visible in the GUI. Tool calls and empty tool
rounds do not add output or blank lines. Visible answer text streams
immediately; if a tool call follows, text that was already streamed remains
visible. JSON output contains only the final round's content. With
`-f markdown` (or the short form `-f md`) the output
is rendered **formatted in the terminal** (ANSI colors: bold headings, lists,
tables, code blocks, blockquotes)
when stdout is a terminal — the answer streams line by line (incomplete)
lines are held back so markup is never split mid-construct). When piped (or
with `NO_COLOR` set for the colors), the
raw markdown source is printed instead; the `chats`/`models` tables are
rendered as aligned columns on a terminal and as markdown tables when piped. The
session ID of a new chat is printed to stderr, and `okapi chats` lists all chats
with their IDs. `okapi models` queries every enabled backend's model list
(`listModels`) and prints it in the same formats. Backend errors are printed as
readable messages (a JSON error body like `{"error":"..."}` is unwrapped); on a
"model not found" failure (HTTP 404) `okapi` also lists the backend's available
models on stderr and hints at `okapi models`. The exit code is 0 on
success, 1 on backend errors and 2 on usage errors.

### Debugging streaming issues

When a model's reply looks truncated or garbled, run with stream debugging
turned on:

```bash
OCAPI_DEBUG_SSE=1 ocapi
```

Every chunk read from the network (as hex and as text), every parsed SSE
event and the accumulated message text are then written to a log file
`sse-debug-<timestamp>.log` in the app data directory, and streamed messages
are traced on stderr (`[ocapi debug] tokenReceived …`). The log makes the
exact wire bytes of a problematic conversation available for bug reports.

### Debugging the MCP tool-call loop

When tool calls are not executed, loop endlessly, or their results seem to be
missing from the model's context, run with tool debugging turned on:

```bash
OCAPI_DEBUG_TOOLS=1 ocapi
```

Every step of the tool-call loop is then traced on stderr
(`[ocapi tools] …`): which tool calls the model requested (id, name,
arguments), how each call is resolved (server, tool name, permission
decision, whether `tools/call` is sent), every tool result appended to the
session, the full session state before each new round, and the exact
`messages` array sent to the model on every `sendMessage` call — so it is
visible whether tool results reached the model's context.
The setting adds no overhead when unset.

### Debugging built-in browser pages

Remote websites' JavaScript console messages are suppressed in headless CLI
mode so they do not mix with the command output. Set `OKAPI_DEBUG_BROWSER=1`
to forward these messages to stderr while troubleshooting. Console logging in
the GUI browser is unchanged.

### Ollama: models ignoring previous messages

Ollama renders the system prompt, the full conversation history and every
MCP tool definition into a single prompt and — unlike the Ollama CLI —
defaults to a small context window (`num_ctx`, typically 4096 tokens). When
the prompt does not fit, Ollama silently drops the oldest messages first, so
the model answers without any knowledge of earlier turns. ocapi therefore
requests `options.num_ctx` with every Ollama chat request. The window size
is the backend's **Context window** setting under Settings → Backends
(default 8192; raise it for big local models, or set it to *Server default*
to keep the server's own value).

### Debugging the chat element rendering

When thinking phases, tool calls and the answer of one assistant message do
not appear in the order they happened, run with chat rendering debugging
turned on:

```bash
OCAPI_DEBUG_CHAT=1 ocapi
```

Every message pushed to the chat view is then traced on stderr
(`[ocapi chat] …`): its thinking phases, its tool calls (id, name, status)
and the exact `elementOrder` (`thinking:<i>` / `tool:<i>` tokens) the view
renders in sequence. The setting adds no overhead when unset.

## Project layout

```
src/
  main.cpp                 application entry point
  core/                    messages, chat sessions, backend + MCP configuration and registries
  backends/                IBackend interface, SSE client/parser, one class per provider
                           family, MCP client (stdio + HTTP transports)
  ui/                      main window, sidebar, chat view/delegate, composer, backend and
                           MCP server dialogs
tests/                     Qt Test unit tests
resources/icons/ocapi.png  application icon
data/                      XDG desktop entry
```

## License

GPL-3.0-or-later, see [LICENSE](LICENSE).
