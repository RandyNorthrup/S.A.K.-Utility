# Architecture

What S.A.K. Utility is made of: its programs, its libraries, how they talk to each other, where it keeps data and
which servers it contacts. Read this before a first change. How to write the code is in
[CODING_STANDARDS.md](CODING_STANDARDS.md); why it is safe is in [ASSURANCE_CASE.md](ASSURANCE_CASE.md).

S.A.K. is a desktop program for Windows, written in C++23 with Qt 6. It is a folder you unzip and run: no installer,
no service, no driver of its own, and no server that belongs to the project.

```mermaid
flowchart LR
    person([Technician]) --> app
    subgraph package [The program folder]
        app["sak_utility.exe<br>window, no administrator rights"]
        helper["sak_elevated_helper.exe<br>administrator"]
        web["QtWebEngineProcess.exe<br>sandboxed page display"]
        mcp["sak_utility.exe as tool server<br>one child process"]
        tools["Bundled tools<br>aria2, Chocolatey, 7-Zip, ..."]
        data[("data folder")]
    end
    app <-->|named pipe| helper
    app <-->|Qt WebEngine| web
    app <-->|stdin and stdout| mcp
    app --> tools
    app <--> data
    mcp <-->|named pipe| relay["sak_utility.exe as relay<br>started by Chrome"]
    relay <-->|native messaging| chrome[Chrome extension]
    app <-->|HTTPS| internet([Servers the technician's task needs])
```

## Programs

| Program | Rights | What it does |
|---|---|---|
| `sak_utility.exe` | The user's own. It can be restarted as administrator | The window and nearly all of the work |
| The same file as a **tool server** (`SAK_WIN32_MCP_MODE=1`) | The same as the window that started it | Runs the AI assistant's Windows and browser tools in a process of their own. Speaks MCP: one JSON message per line over stdin and stdout |
| The same file as a **browser relay** | The user's own | Chrome starts it through native messaging and it passes messages between the extension and the tool server |
| `sak_elevated_helper.exe` | Administrator | Runs a fixed list of tasks for the window. Starts when one is needed, after Windows asks for permission, and ends after five idle minutes |
| `QtWebEngineProcess.exe` | Chromium's sandbox | Draws the AI chat, the Workflows page and email messages |
| `sak_apfs_writer_cli.exe`, `sak_hfs_writer_cli.exe` | The caller's | Write Mac (APFS and HFS+) disks from the command line. Used for certification |

Long work runs in worker threads, never in the window's thread. A child process that works for S.A.K. belongs to a
Windows Job that ends it when S.A.K. ends (`include/sak/windows_process_job.h`). The one exception is the image server
that Windows' own DISM starts for a mounted image. Programs S.A.K. only opens for you, such as Notepad or a Windows
tool, keep running.

## Libraries

Each source file is compiled once, into the library that owns it. The programs and the tests link the libraries. A
library uses only what is above it in this table.

| Library | Source | Holds |
|---|---|---|
| `sak_foundation` | parts of `src/core` | Logging, process starts, paths, safe file operations, number parsing |
| `sak_partition_fs` | parts of `src/core` | Disk and file system formats: APFS, HFS+, ext, swap, compressed images |
| `sak_core` | `src/core`, `src/threading`, `src/actions` | The features themselves, without a window: backup, duplicate search, network tools, packages, image downloads, email files, diagnostics, partitions. The quick actions and the workers |
| `sak_flow_placeholders`, `sak_secret_redaction`, `sak_html_scanner` | small parts of `src/flow`, `src/ai`, `src/core` | One rule set each, shared by several libraries: workflow placeholders, removing secrets from text, reading untrusted HTML |
| `sak_win32mcp` | `src/win32mcp` | The assistant's Windows and browser tools |
| `sak_ai_core` | `src/ai` | The assistant without a window: models, keys, approvals, tools, sessions |
| `sak_flow` | `src/flow` | Workflows: storing, checking and running them. The built-in ones are compiled in |
| `sak_web_host_policy` (DLL) | `src/gui/web_host` | What a page may load and do. Knows nothing of the rest of the program |
| `sak_gui` | `src/gui` | All windows, panels and dialogs |
| `sak_web_host` (DLL) | `src/gui/web_host` | The glue to Qt WebEngine. Loaded only when a page is shown |

`src/elevated` holds the helper's own code, `src/tools` the two command line writers. Headers are in `include/sak`.
Web pages and the built-in workflows are in `resources`. Tests are in `tests/unit`, with the helpers they share in
`tests/support`.

The split that matters most: **a feature lives in `sak_core` and has a test without a window; the panel only shows
it.** The AI assistant and Workflows call the same code through `AppActionRegistry`, not through the buttons.

## How the parts talk

| Between | Channel | Who may connect | Limits |
|---|---|---|---|
| Window and elevated helper | Named pipe with a random name (`elevated_pipe_protocol.h`) | Local only. Each side checks that the other is the expected process and program file | 4 MB per message, a deadline for each, unknown messages refused |
| Window and tool server | stdin and stdout of a child process | Only the process that started it | 4 MiB per line |
| Tool server and browser relay | Named pipe (`browser_bridge_pipe`) | The current user and SYSTEM. The relay must be this program, started by Chrome | A first message over 4 KiB is refused |
| Relay and Chrome | Chrome's native messaging | One extension ID | Chrome's own |
| Window and web page | Qt WebChannel (`sak_web_host`) | Pages that ship with the program. An email gets no channel | Checked by `sak_web_host_policy` |
| Browser sign-in and window | One HTTP request to `127.0.0.1` on a random port | Must carry the sign-in's secret state | 8 KiB, 10 minutes |

Two windows never share one data folder: the second start brings the first window to the front
(`single_instance_guard`).

## Where data is kept

Everything is in the `data` folder beside the program, so the program can be moved as a whole. If that folder cannot be
written, S.A.K. says so and does not look for another place (`src/core/app_paths.cpp`).

| Folder or file | Content |
|---|---|
| `data\config\Utility.ini`, `data\config\ui_state.ini` | Settings, and the window's size and layout |
| `data\credentials\model_vault.sakvault` | AI keys and sign-ins ([CRYPTOGRAPHY.md](CRYPTOGRAPHY.md) says how they are protected) |
| `data\ai_sessions` | AI conversations and what the assistant did |
| `data\flows` | Your workflows and their run history |
| `data\logs` | Log files |
| `data\temp` | Work files of a run. Removed when it ends, or at the next start |
| `data\browser_bridge`, `data\browser_extension` | Browser control, only when it is turned on |
| `data\chocolatey` | The bundled package manager's state |

Backups, reports and downloads go where you choose. What S.A.K. writes outside its folder is listed in the
[threat model](SECURITY_THREAT_MODEL.md#what-browser-control-leaves-outside-the-programs-folder-exceptions-to-the-portable-rule):
the few registry values browser control needs, and two things Windows itself rewrites.

## What you can call from outside

S.A.K. has no service that other programs connect to, and no public library interface. A network port is open only
while you run the LAN transfer test or the iPerf3 server in Network tools, or while a browser sign-in waits. These are
its outside interfaces:

| Interface | Where it is described |
|---|---|
| The window | [README](../README.md) |
| Command line of `sak_utility.exe`: `--smoke-test`, `--accessibility-audit`, `--accessibility-audit-output=<file>`, `--no-splash` | `src/main.cpp` |
| Workflow files you can export and import | `include/sak/flow/flow_bundle.h`. An import shows every command the workflow would run before anything is saved |
| Backup files and their manifest | `include/sak/backup_file_codec.h`, `include/sak/user_profile_types.h` |
| The MCP tool server | `src/win32mcp`. Made for the window above it: it has no setup for other MCP clients |

## Servers it contacts

S.A.K. contacts a server only for something you started or turned on. It sends no usage data.

| For | Server |
|---|---|
| The AI assistant | The AI service you set up, or one on your own PC or network. Microsoft Learn and Context7 for documentation. Pages the assistant reads |
| Installing and updating programs | `community.chocolatey.org`, and the program makers' servers that a package names |
| Image library | The makers' servers in `resources/image_catalog/catalog.json` |
| Windows ISO | `api.uupdump.net` for the file list, and Microsoft for the files |
| Checking programs for known vulnerabilities | CISA, NVD, OSV and the GitHub advisory database |
| Speed test | `speed.cloudflare.com`, or the iPerf3 server you name |
| Network tools | The addresses you enter |
| Pictures in an email | The address in the email, only after you turn on **Images** |

How those connections are protected is in [CRYPTOGRAPHY.md](CRYPTOGRAPHY.md#network-connections).

## Dependencies

**How they are chosen.** First what Windows and Qt already have. A new part must have a license that may be shipped
with the AGPL, have a maintainer, and do something that would be wrong to write ourselves, such as compression or a
page engine. The smallest one that does the job wins.

**What they are and how they get here:**

| Part | Comes from | Pinned by |
|---|---|---|
| Qt, with Qt WebEngine | Qt's own download server, as shared libraries | The version in `.github/actions/windows-build-env/action.yml` |
| zlib, bzip2, liblzma | vcpkg | The `builtin-baseline` commit in `vcpkg.json` |
| lzfse, Monocypher, qrcodegen, the list of AI models | Copies in `third_party`, `src/third_party` and `vendor` | The repository itself |
| The Chrome extension | A copy in `browser/shared-extension` | `browser/shared-extension.lock.json` |
| The chat page's JavaScript | npm, bundled once into `resources` | SHA-256 values in `scripts/bundle_chat_ui.ps1` |
| Bundled programs: aria2, Chocolatey, 7-Zip, smartctl, iPerf3, the UUP converter, file system tools | The makers' releases, or built from their source | SHA-256 values in the `scripts/bundle_*.ps1` and `scripts/build_*.ps1` scripts and in `tools/filesystem/manifest.json` |
| Build and check tools (Python) | PyPI | `requirements-gates.txt`, each with its hash |
| GitHub Actions | GitHub | A full commit hash in each workflow |

**How they are tracked.** [THIRD_PARTY_LICENSES.md](../THIRD_PARTY_LICENSES.md) lists each part that ships, with its
version and license; `scripts/check_third_party_licenses.ps1` fails when one is missing. Dependabot reports known
problems in the Python tools and the Actions. What happens with a known vulnerability in a part is in
[SECURITY.md](../SECURITY.md#how-the-project-handles-findings-in-its-code-and-its-parts).

An update is a normal change: new version, new hash, the full set of checks, and a line in the
[changelog](../CHANGELOG.md).

## From a commit to a release

1. Each commit runs the quick checks (`.pre-commit-config.yaml`).
2. Each push to `dev` and each pull request builds everything and runs every test (`.github/workflows/ci.yml`).
3. Each night the slow checks run: static analysis of all code, coverage, and the tests under AddressSanitizer
   (`.github/workflows/nightly.yml`).
4. A version tag on a commit that passed step 2 builds the release, starts it from a clean folder, checks it, signs it
   and publishes it with its checksums (`.github/workflows/release.yml`).

What a release must pass is in [RELEASE_READINESS.md](RELEASE_READINESS.md).
