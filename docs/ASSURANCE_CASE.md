# Assurance case

Why you can expect S.A.K. Utility to be safe to use, and where that ends. Each claim names the code that makes it true
and a test that fails when it stops being true. Tests are in `tests/unit`; CI runs them on every pull request and
every push to `dev` and `main`.

The [threat model](SECURITY_THREAT_MODEL.md) has the full list of assets, boundaries and required controls. This
document is the argument that they are in place. Words used here are explained in [ARCHITECTURE.md](ARCHITECTURE.md).

## What we claim

S.A.K. runs on a technician's PC and on other people's PCs, often as administrator, with their files. So the claims
are:

1. [It does not give another program administrator rights.](#1-it-does-not-give-another-program-administrator-rights)
2. [It changes or deletes only what you chose.](#2-it-changes-or-deletes-only-what-you-chose)
3. [The AI assistant does not act beyond what you allowed.](#3-the-ai-assistant-does-not-act-beyond-what-you-allowed)
4. [A hostile file, email, web page or disk does not take over the PC through it.](#4-hostile-input-does-not-take-over-the-pc)
5. [What it downloads is what its maker published.](#5-what-it-downloads-is-what-its-maker-published)
6. [Passwords, keys and backups stay private.](#6-passwords-keys-and-backups-stay-private)
7. [The release you run is the one this project made.](#7-the-release-you-run-is-the-one-this-project-made)

**Assumed:** Windows and its administrators are trusted, and the PC is not already taken over. A program that runs as
you can do what you can do, and S.A.K. cannot protect you from it. An administrator can do anything.

## Who might attack

| Attacker | Wants | Main answer |
|---|---|---|
| Another program on the PC, without administrator rights | Administrator rights through the helper, or a file S.A.K. writes as administrator | Claims 1 and 2 |
| Someone who made a file, an email, a disk or a backup you open | To run code, or write outside the target folder | Claim 4 |
| A web page or document the AI assistant reads | To make the assistant do something for it | Claim 3 |
| Someone on the network, or a hacked download server | To swap a download | Claim 5 |
| Someone who finds the USB drive | The AI keys and backups on it | Claim 6 |
| Someone who offers a changed copy of S.A.K. | To have you run it | Claim 7 |

## Trust boundaries

Data crosses from less trusted to more trusted at these places, and is checked there:

| Boundary | Check |
|---|---|
| Window (no administrator rights) to the elevated helper | Who is asking, then a fixed list of tasks, then the values of the task |
| AI model to the PC | Every tool call goes through the permission rules before it runs |
| Web page to the Chrome extension to the assistant | Page content is data. Only S.A.K.'s own prompt approves an action |
| Email or chat page to the window | The page runs in Chromium's sandbox, and can load and call only what the policy names |
| Files and disks to their readers | Every size, count and offset is checked before it is used |
| Internet to the PC | TLS with certificate checks, size limits, checksums or signatures |
| Another Windows, or another person's account, to this PC | Opened as a copy or a loaded registry file with a name of its own, and always closed again |

## The argument

### 1. It does not give another program administrator rights

- The window runs without administrator rights. Work that needs them goes to a separate helper, which knows a fixed
  list of tasks and refuses anything else (`elevated_task_dispatcher`, `sak_elevated_helper_main.cpp`).
- The pipe between them has a random name and takes no remote clients. The helper checks that the other end is its own
  parent process running S.A.K.'s own program file, and the window checks the helper in the same way. Messages have a
  size limit and a deadline. Tests: `test_elevated_pipe_protocol`, `test_elevated_helper_connection`.
- Before anything starts as administrator, each program file and DLL in the folder is checked against the list built
  into the program, or must have the same signer, and is then held open so it cannot be swapped. A planted or changed
  DLL stops the start. Test: `test_program_integrity` (`cleanFolderIsHeldAndAPlantedDllRefused`,
  `tamperedPinnedFileIsRefused`).
- A program running as administrator does not look for DLLs in the current folder or in `PATH`. Test:
  `test_elevation_hardening`.

**Limit:** if Windows cannot protect the folder S.A.K. runs from, such as a FAT32 drive, another program can change
files between two runs. The check then refuses to go on; it does not repair the file.

### 2. It changes or deletes only what you chose

- Writes and deletes that matter go through functions that do not follow links: a folder swapped for a link is refused,
  not followed (`no_follow_fs`). Test: `test_no_follow_fs`.
- A disk that is about to be erased for a boot drive is checked twice: Windows must say that it is not the system disk
  and not read-only, and right before the erase it must still be the same disk. If Windows cannot say, S.A.K. refuses
  (`target_disk_guard`). Test: `test_ventoy_drive_writer`.
- Destructive actions ask first and name what they change. For a workflow or the assistant, claim 3 applies as well.
- An offline Windows is read from copies and never written. Another person's registry is always unloaded again. Test:
  `test_hive_lease`.

**Limit:** if you confirm the wrong disk, its data is gone.

### 3. The AI assistant does not act beyond what you allowed

- The model only proposes. Each tool call is classified and checked against the mode you chose
  (`ai_permission_engine`, `ai_command_guard`). Tests with the same names.
- The most serious questions are asked in a native window of S.A.K., so no page and no model text can answer them
  (`ai_approval_service`).
- No click or key press in the browser is sent without your confirmation, in any mode. Each command belongs to one
  tab. You can stop all of it with one button. Tests: `test_browser_bridge_security`, `test_browser_bridge_pipe`.
- A workflow step goes through the same checks as a request from the chat. Its author cannot play down its risk, and an
  import shows every command first. Tests: `test_flow_lint` (`riskBelowTheCommandsClassIsAnError`,
  `unsafeShellTemplatesAreErrors`), `test_flow_bundle` (`importBreakingPolicyIsRefused`).
- The assistant cannot skip a checksum, and a package with a wrong one is never installed.
- Everything it does is written down in the session, with secrets removed.

**Limit:** a model can be talked into proposing something bad by text it reads. The questions are there for this.
Unattended mode asks once, when you start it, and then not again: it refuses the worst steps and runs the rest. Use it
only for work you know.

### 4. Hostile input does not take over the PC

- Email is shown with JavaScript off, no network and no way to call into the program. Pictures from the internet stay
  off until you turn them on. Tests: `test_email_html_sanitizer`, `test_web_host_policy`, `test_web_host_pages`
  (`untrustedPage_staysInert`, `permissions_areNeverGranted`).
- Chromium's sandbox is never turned off, also when S.A.K. runs as administrator. Test:
  `test_web_host_elevated_sandbox`.
- Readers for disks, mail files, archives and backups check every length against what is really there. Unpacking has a
  limit, so a small file cannot fill the disk or the memory. Test: `test_bounded_inflate`.
- 21 test programs (`test_fuzz_*`) feed these readers broken and random input. 20 of them run on every push to `dev`
  and `main`; all 21 run in the nightly build with AddressSanitizer, which stops at the first bad memory access.
- Commands are started with a list of arguments, not by putting text into a shell line. A Windows program is started by
  its full path.

**Limit:** the program is written in C++. The tests and compiler settings below make memory errors less likely; they
do not rule them out.

### 5. What it downloads is what its maker published

- Connections use TLS 1.2 or later and always check the certificate ([CRYPTOGRAPHY.md](CRYPTOGRAPHY.md)). Tests:
  `test_ai_model_transport` (`plainHttpToAnotherHostIsRefused`), `test_image_download_pipeline`
  (`aria2cResumesChecksTheCertificateAndBoundsItsTries`).
- Images are checked against a checksum, and against the maker's signature where the maker signs. Weak signatures are
  refused. Test: `test_openpgp` (`sha1DocumentSignatureIsRefused`, `shortRsaKeyIsRefused`).
- A package without a checksum is refused, and its installer must come over HTTPS. Test:
  `test_package_internalization_engine` (`isAllowedInstallerUrl_acceptsOnlyHttps`,
  `installerVerified_failsClosedOnMissingChecksum`).
- The bundled tools are checked against known SHA-256 values when the release is built, and are part of the list in
  claim 1.

**Limit:** a few makers publish only an old checksum. [CRYPTOGRAPHY.md](CRYPTOGRAPHY.md#old-algorithms) lists each and
what that means. If a maker's own server is hacked and the maker does not sign, S.A.K. cannot notice.

### 6. Passwords, keys and backups stay private

- AI keys are stored in one file in S.A.K.'s folder and sent only to the server they were saved for. Test:
  `test_ai_model_credential_store` (`aKeyIsSentOnlyToTheOriginItWasSavedFor`,
  `nothingIsWrittenOutsideTheAppFolder`).
- Secrets are removed from the assistant's sessions, tool results and reports, and wiped from memory after use. Tests:
  `test_ai_credential_store`, `test_secure_memory`.
- Backups can be encrypted with AES-256 and are checked before they are opened, so a wrong password or a changed file
  gives an error, not damaged data. Tests: `test_encryption`, `test_backup_file_codec`.

**Limit:** the key file has no passphrase until you set one, so whoever has the drive has the keys. The program says
so. An encrypted backup still shows file names and sizes.

### 7. The release you run is the one this project made

- Releases are built by a public workflow on GitHub's machines from a version tag, and only from there.
- The program files are signed, and `SHA256SUMS.txt` lists the hash of each download.
  [SECURITY.md](../SECURITY.md#check-your-download) shows both checks.
- No signing key is stored anywhere in the project: the workflow signs in for a few minutes, and only version tags
  may do so.
- Version tags and `main` cannot be moved or deleted by a push (GitHub rulesets).

**Limit:** a second person cannot yet rebuild the release and get the same bytes
([#123](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/123)), and one person reviews and releases
([GOVERNANCE.md](../GOVERNANCE.md)).

## Design principles

The principles are those of Saltzer and Schroeder, and how S.A.K. applies them:

| Principle | In S.A.K. |
|---|---|
| Keep it simple | One way to do each thing: one process runner, one elevated pipe, one set of safe file functions, one list for redaction. Functions have a size limit that CI checks |
| Deny by default | Unknown tasks, messages, tools, file types and settings values are refused. A check that cannot run counts as failed |
| Check every time | The helper checks each request, not only the first. A disk or file is checked again just before it is changed |
| Open design | The source, this document and the limits are public. Nothing relies on a secret in the program |
| Separate privileges | Administrator work is in its own process. Dangerous assistant actions need the model's request and your answer |
| Least privilege | The window runs without administrator rights, pages run in a sandbox, and GitHub workflows start with read-only access |
| Share little | Each data folder belongs to one running S.A.K. Each assistant session has its own tabs and clipboard |
| Easy to use safely | The safe choice is the default one: no certificate questions, pictures off in email, a question before deleting. Where the easy choice is the weaker one (the key file without a passphrase), the program says so |
| Limited ways in | No service, no open port except while you run a test that needs one. Browser control is off until an administrator turns it on |
| Check input by what is allowed | Values are compared with a list or a pattern of what is valid, not with a list of what is bad |

## Common weaknesses

| Weakness | What stops it |
|---|---|
| Memory errors: writing or reading outside a buffer, use after free (CWE-787, 125, 416, 190) | Qt and standard containers, checked arithmetic in the readers, compiler warnings as errors with `/sdl`, fuzz tests, AddressSanitizer each night. In the build: Control Flow Guard, address randomization and no executable data |
| Command injection (CWE-78, 77) | Argument lists instead of shell text, full paths, values checked before they go into a script. Test: `test_input_validator` |
| Writing outside a folder, following links (CWE-22, 59) | `no_follow_fs`, names from archives and servers are checked. Tests: `test_no_follow_fs`, `test_fuzz_uup_manifest_guard` |
| Loading a planted DLL (CWE-427) | Limited DLL search in every program, and claim 1's file check |
| Script in an email or page (CWE-79) | JavaScript off in email, a strict content policy for S.A.K.'s own pages |
| Missing or wrong permission check (CWE-862, 863, 269) | One place for each: the helper's list, the permission engine, the web host's policy |
| Trusting a certificate without a check (CWE-295) | Certificate checks are never turned off |
| Secrets in code or logs (CWE-798, 532) | Secret scans on each commit, push and pull request, and GitHub's push protection. Redaction before something is saved |
| Weak cryptography (CWE-327, 328, 338) | [CRYPTOGRAPHY.md](CRYPTOGRAPHY.md) lists every use. Random values for security come from Windows |
| Using up memory or disk (CWE-400, 409) | Size limits and deadlines on messages, downloads, unpacking and child processes |

Static analysis looks for these in all code: compiler warnings as errors in every build, clang-tidy on each push,
cppcheck on each commit and over all code each night, and GitHub code scanning.

## Security reviews

Two rounds in November 2026 went through the program for security problems. What was found and how it was fixed is in
[RELEASE_READINESS.md](RELEASE_READINESS.md), under these headings:

- "Security round: an administrator's S.A.K. on a drive other accounts can write to" (claims 1 and 2)
- "Security round sec2: listeners, hostile remote data, signing and gate pins" (claims 4, 5 and 7)

Each problem was confirmed in the code before it was fixed, and each fix has a test that fails without it. The work was
done inside the project, with AI coding agents. A review for each minor version is planned
([#130](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/130)).

## What is not covered

- Shadow stacks (Intel CET) are not turned on yet
  ([#158](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/158)).
- No test yet shows for every kind of download that a bad certificate is refused
  ([#81](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/81)).
- No outside company has audited the program.

If you find a claim that is not true, please [report it](../SECURITY.md).
