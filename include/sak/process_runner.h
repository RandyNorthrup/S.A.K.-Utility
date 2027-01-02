// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak {

/// @brief Result of an external process execution including exit code, output, and status flags
struct ProcessResult {
    /// @brief Process exit code. Defaults to -1 (fail closed) so a ProcessResult that
    ///        was never actually run cannot report success: succeeded() requires
    ///        exit_code == 0, and every real run assigns the child's true exit code.
    int exit_code{-1};
    /// @brief QProcess::ExitStatus as an int: 0 == NormalExit, 1 == CrashExit.
    int exit_status{0};
    bool timed_out{false};
    bool cancelled{false};
    QString std_out;
    QString std_err;

    /// @brief True if captured output hit the hard accumulation ceiling and some
    ///        output was dropped from std_out/std_err (memory-exhaustion guard).
    bool output_truncated{false};

    /// @brief ChildProcessPolicy::WaitForJobEmpty only: processes the program started were still
    ///        running when the bounded wait ran out, so the Job stopped them. std_err says so. The
    ///        exit code stays the root's; the caller decides what an unfinished family means.
    bool descendants_stopped{false};

    /// @brief Check if the process completed successfully (no timeout, a normal
    ///        (non-crash) exit, and exit code 0).
    /// @note Does NOT consider cancellation -- see completedSuccessfully(). A crash
    ///       that still leaves exit_code 0 is rejected via exit_status (0 ==
    ///       QProcess::NormalExit), so a crashed child never passes as a success.
    [[nodiscard]] bool succeeded() const noexcept {
        return !timed_out && exit_status == 0 && exit_code == 0;
    }

    /// @brief Check if the process ran fully to a clean finish: not timed out,
    ///        NOT cancelled, a normal (non-crash) exit, and exit code 0.
    /// @note Stricter than succeeded(): a canceled process (which may still
    ///       report exit_code 0 depending on how it was torn down) is NOT a
    ///       success. Use this when reporting an operation's outcome so a
    ///       canceled/aborted run is never reported as having succeeded.
    [[nodiscard]] bool completedSuccessfully() const noexcept {
        return !timed_out && !cancelled && exit_status == 0 && exit_code == 0;
    }
};

/// @brief Append @p chunk to @p target without letting @p target exceed @p cap
///        characters.
/// @return true if any characters had to be dropped (target already full, or the
///         chunk was clipped to fit).
/// @note Bounds process-output accumulation so a runaway child cannot exhaust
///       memory; the live on_output stream still receives every chunk in full.
///       Exposed for unit testing.
[[nodiscard]] bool appendCappedOutput(QString& target, const QString& chunk, qsizetype cap);

using CancelCheck = std::function<bool()>;
using ProcessOutputCallback = std::function<void(const QString& chunk, bool is_stderr)>;
using ProcessStartedCallback = std::function<void(qint64 process_id)>;

/// What a run does with processes the program leaves behind in its kill-on-close Job when it
/// exits. Either way nothing outlives the run: the Job is always emptied before it closes.
enum class ChildProcessPolicy : std::uint8_t {
    /// About 1 s for the family to finish, then it is stopped and the run fails. Right for tools
    /// whose children are an implementation detail.
    KillOnRootExit,
    /// Wait, up to ProcessRunOptions::job_wait_ms and cancellable, for every process in the Job.
    /// Installers and uninstallers: NSIS uninstallers copy themselves to %TEMP%, relaunch and exit
    /// at once, and a Chocolatey package can leave its installer finishing. On timeout the family
    /// is stopped and ProcessResult::descendants_stopped says so -- never a silent kill-and-fail.
    WaitForJobEmpty,
};

struct ProcessRunOptions {
    ChildProcessPolicy child_policy{ChildProcessPolicy::KillOnRootExit};
    /// WaitForJobEmpty: how long the family may run on after the program itself exits (> 0).
    int job_wait_ms{0};
    /// The program stays in its kill-on-close Job, the processes it starts do not
    /// (JobChildren::MayLeave). Set by windows_image servicing's DISM /Mount-Image runs alone:
    /// wimserv.exe must outlive dism.exe until the unmount. Every other run leaves it false.
    bool children_leave_job{false};
};

struct ProcessStreamingRequest {
    QString program;
    QStringList args;
    int timeout_ms{0};
    ProcessOutputCallback on_output;
    ProcessStartedCallback on_started;
    CancelCheck should_cancel;
    ProcessRunOptions options{};
    /// The child's environment; unset = this process's.
    std::optional<QProcessEnvironment> environment{};
    /// Written to the child's standard input, which then closes. Empty = closed at once.
    QByteArray std_in{};
    /// The child's working directory, for a tool that reads its own files relative to it
    /// (Ventoy2Disk). Empty = the default: app_paths::childWorkingDirectory() (W-D9; System32
    /// when this process is elevated). When set it must be an absolute path to an existing
    /// directory, or the run is refused before starting.
    QString working_directory{};
};

/// The longest script PowerShell is given on its command line. Windows limits a whole command line
/// to 32,767 characters, including the program's path and the other arguments.
inline constexpr qsizetype kMaxPowerShellCommandLineScriptChars = 30'000;

/// How to hand a script to powershell.exe. A longer script than a command line can hold reads
/// itself from standard input, so it stays off the disk, where an unelevated program could reach it
/// before an elevated PowerShell ran it.
struct PowerShellInvocation {
    QStringList args;
    QByteArray std_in;
};

[[nodiscard]] PowerShellInvocation powerShellInvocation(const QString& script,
                                                        bool no_profile,
                                                        bool bypass_policy);

[[nodiscard]] ProcessResult runProcess(const QString& program,
                                       const QStringList& args,
                                       int timeout_ms,
                                       const CancelCheck& should_cancel = {},
                                       const ProcessRunOptions& options = {});
[[nodiscard]] ProcessResult runProcessWithEnvironment(const QString& program,
                                                      const QStringList& args,
                                                      int timeout_ms,
                                                      const QProcessEnvironment& environment,
                                                      const CancelCheck& should_cancel = {});
[[nodiscard]] ProcessResult runPowerShell(const QString& script,
                                          int timeout_ms,
                                          bool no_profile = true,
                                          bool bypass_policy = true,
                                          const CancelCheck& should_cancel = {});
[[nodiscard]] ProcessResult runProcessStreaming(const ProcessStreamingRequest& request);

/// @brief What a PowerShell error says, in words a person can read: its own message, without the
///        lines after it that say where it was raised ("At line:", "+ ..."), the cmdlet's name in
///        front ("Repair-Volume : "), a Write-Error's position in front (the script's text or path,
///        then " : "), a Storage cmdlet's "Activity ID: {...}", or PowerShell's account of a .NET
///        method's own exception ("Exception calling ..."). Empty when @p std_err has no message.
///        Every place a PowerShell error reaches a dialog, a status line or a report shows it
///        through this; a log keeps the whole of it.
[[nodiscard]] QString readablePowerShellError(const QString& std_err);

/// @brief Test-only fault-injection seam for the process launchers (R5-G14-17).
///
/// When an injector is installed, EVERY process launch -- runProcess, runProcessWithEnvironment,
/// runPowerShell, runProcessStreaming, the detached launchers, and openWebUrlInShell (program: the
/// address; args: the working directory the browser would get) -- consults it
/// first. If the injector returns a ProcessResult, that result is returned WITHOUT launching any
/// process; detached launchers map completedSuccessfully() to their bool result. Returning nullopt
/// lets the real launch proceed (pass-through). The
/// default is no injector, so production pays a single null check and behaves identically;
/// production code never installs one. Install through ScopedProcessFaultInjector so an armed
/// injector can never leak out of a test into the next.
using ProcessFaultInjector =
    std::function<std::optional<ProcessResult>(const QString& program, const QStringList& args)>;

/// @brief Install (or, with a null injector, clear) the process fault injector. Test-only.
void setProcessFaultInjectorForTesting(ProcessFaultInjector injector);

/// @brief RAII installer: arms @p injector for its lifetime and restores the previous state
///        (normally none) on destruction, so a test cannot leave the launchers armed.
class ScopedProcessFaultInjector {
public:
    explicit ScopedProcessFaultInjector(ProcessFaultInjector injector);
    ~ScopedProcessFaultInjector();
    ScopedProcessFaultInjector(const ScopedProcessFaultInjector&) = delete;
    ScopedProcessFaultInjector& operator=(const ScopedProcessFaultInjector&) = delete;
    ScopedProcessFaultInjector(ScopedProcessFaultInjector&&) = delete;
    ScopedProcessFaultInjector& operator=(ScopedProcessFaultInjector&&) = delete;

private:
    ProcessFaultInjector m_previous;
};

/// @brief Resolve a System32-relative executable to its absolute path so a trusted
///        system tool cannot be hijacked by a PATH/CWD-planted binary of the same
///        name when launched from an elevated process. @p relativeExe is joined under
///        the real system directory (GetSystemDirectoryW), e.g. "netsh.exe" or
///        "WindowsPowerShell/v1.0/powershell.exe". Returns an empty string (the caller
///        MUST fail closed) if the system directory cannot be resolved.
[[nodiscard]] QString system32Path(const QString& relativeExe);

/// @brief Security brief 4c: what a child of an elevated S.A.K. starts with. It starts in
///        System32, never in the directory this process was started from (a folder another account
///        may write to), and with NoDefaultCurrentDirectoryInExePath=1, so neither cmd.exe nor
///        CreateProcess looks in its current directory for a program named without a path.
///        @p environment is the caller's (null: this process's). The runner applies this to every
///        child when this process is elevated; every program it starts is named by a full path, so
///        no caller needs another working directory.
void applyElevatedChildDefaults(QProcess& process, const QProcessEnvironment* environment);

/// @brief Absolute path to the Windows-shipped powershell.exe
///        (System32\\WindowsPowerShell\\v1.0). Launching the unqualified
///        "powershell.exe" resolves through the CreateProcess search order -- which
///        includes the current directory ahead of System32 -- so an attacker who
///        plants a powershell.exe on that search path gets it run, worse still by an
///        elevated caller. Returns an empty string when the system directory cannot
///        be resolved or the interpreter is not present there; every caller MUST fail
///        closed on empty instead of falling back to the bare name.
[[nodiscard]] QString systemPowerShellPath();

/// @brief Same as system32Path but rooted at the Windows directory itself
///        (GetWindowsDirectoryW) rather than System32, for the tools that live there --
///        explorer.exe most notably, which is NOT a System32 binary. Returns an empty
///        string (the caller MUST fail closed) if the Windows directory cannot be
///        resolved.
[[nodiscard]] QString windowsDirPath(const QString& relativeExe);

/// @brief Resolve a BARE executable name (no path separator) to an absolute path, fail-closed.
///
/// CreateProcess searches the CURRENT DIRECTORY ahead of PATH, so launching a bare name lets a
/// binary planted in the working directory win. System32 wins first -- both by exact name and
/// with the PATHEXT suffixes applied, because a model naturally writes "whoami" rather than
/// "whoami.exe" and the exact check alone would fall through to PATH for every extensionless
/// spelling. Only the ABSOLUTE entries of PATH are then searched; "." and relative entries are
/// skipped because they resolve against the working directory. Returns an empty string when
/// nothing resolves, and every caller MUST fail closed on that rather than launching the name.
///
/// THIS LIVES HERE BECAUSE IT HAD TWO HOMES. The AI command planner resolved the program at
/// plan time so the approval preview names the binary that will run, and the execution broker
/// resolved it again at launch time as a backstop -- byte-for-byte the same logic, in two files.
/// Fixing the System32 suffix gap in one of them was what made the copies disagree, which is the
/// whole argument for one home.
[[nodiscard]] QString resolveBareExecutable(const QString& name);

/// @brief Identity of an executable FILE, as opposed to the path that currently names it.
///
/// A resolved path is a name, and a name is not a binding. Between the moment a launch target
/// is decided and the moment it launches, the same string can come to mean a different file:
/// the file can be replaced in place, the directory renamed and another put in its place, or a
/// junction/symlink on the path retargeted. Nothing about the string changes.
///
/// @c valid is false when the file could not be examined at all. It is NOT a synthesized
/// "unknown but probably fine": every caller must fail closed on it, because an identity that
/// could not be taken cannot later be compared.
struct ExecutableIdentity {
    /// Volume serial + file index is the Win32 identity of a file: it survives a rename and
    /// differs for a replacement, which is exactly the discrimination a path cannot make.
    quint32 volume_serial{0};
    quint64 file_index{0};
    qint64 size_bytes{-1};
    qint64 last_write_ms{-1};
    bool valid{false};
};

/// @brief Capture the identity of the file at @p absolute_path, or an invalid identity.
///
/// Opens the file for metadata only, sharing read/write/delete: this is a WITNESS, not a lock.
/// Holding a deny-write handle across a human approval would block legitimate updates of a
/// system binary for as long as a dialog sits open, and would still not survive process exit,
/// so the design records what the file WAS and re-checks rather than trying to freeze it.
[[nodiscard]] ExecutableIdentity executableIdentity(const QString& absolute_path);

/// @brief True when both identities are valid AND name the same file with the same size and
///        modification time. Two invalid identities are NOT equal -- absence of evidence must
///        never compare equal to absence of evidence, or an unreadable file would validate
///        against another unreadable file.
[[nodiscard]] bool sameExecutable(const ExecutableIdentity& lhs, const ExecutableIdentity& rhs);

/// @brief Launch a Windows-shipped System32 tool DETACHED, naming it by its absolute path.
///
/// A shell-open ("explorer.exe <uri>", "control.exe /name ...") is resolved through the
/// same CreateProcess search order as any other launch -- current directory and PATH ahead
/// of the system directories -- so a bare name is a hijack vector whether or not the target
/// is an interpreter. Returns false WITHOUT launching anything when the path cannot be
/// resolved; there is deliberately no fall back to the bare name. A non-empty
/// @p working_directory is forwarded as the child's initial directory without changing how the
/// executable itself is resolved; empty means app_paths::childWorkingDirectory() (W-D9).
[[nodiscard]] bool startDetachedSystem32Tool(const QString& relativeExe,
                                             const QStringList& args = {},
                                             const QString& working_directory = {});

/// @brief startDetachedSystem32Tool for a tool that lives directly in the Windows
///        directory (explorer.exe) instead of System32.
[[nodiscard]] bool startDetachedWindowsTool(const QString& relativeExe,
                                            const QStringList& args = {});

/// @brief Launch the program at the absolute path @p program DETACHED, in
///        app_paths::childWorkingDirectory() (W-D9). A relative or bare name is refused (false,
///        nothing started): it would be resolved through the search order.
[[nodiscard]] bool startDetachedProgram(const QString& program, const QStringList& args = {});

/// @brief What every open for the user (openLocalPathInShell, openWebUrlInShell,
///        openMailtoInShell, openInExplorer) does, by S.A.K.'s elevation (owner ruling 2026-11-27):
///        the file, folder, address or Explorer window always opens at the user's own level.
///
/// When S.A.K. is elevated, a program the shell started from this process would carry its
/// administrator token: an elevated browser, mail program or editor (whose Open and Save dialogs
/// reach everywhere). So it is opened by the desktop shell (desktop_shell.h), and when that fails
/// it is refused, with a reason naming what was to open, and never opened directly instead. When
/// S.A.K. is not elevated it is opened directly, as it always was, with the program the shell
/// starts given app_paths::childWorkingDirectory() as its working directory (W-D9).
///
/// The three steps are seams, so a test proves which ran without opening anything.
struct ShellOpenSeams {
    std::function<bool()> is_elevated;
    /// Opens @p target in this process: a file, folder or address with the shell's default
    /// action (@p arguments empty, shown with @p show_command), or the program @p target started
    /// detached with @p arguments. True when it was handed over.
    std::function<bool(const QString& target, const QStringList& arguments, int show_command)>
        open_direct;
    /// desktopShellExecute(target, command_line).
    std::function<std::expected<void, QString>(const QString& target, const QString& command_line)>
        open_through_desktop_shell;
};

/// @brief The real ones: ElevationManager::isElevated, the shell's default action on its own
///        thread or QProcess::startDetached (both in app_paths::childWorkingDirectory()), and
///        desktopShellExecute.
[[nodiscard]] ShellOpenSeams systemShellOpenSeams();

/// @brief RAII installer of test seams for every open for the user; restores the real ones.
class ScopedShellOpenSeams {
public:
    explicit ScopedShellOpenSeams(ShellOpenSeams seams);
    ~ScopedShellOpenSeams();
    ScopedShellOpenSeams(const ScopedShellOpenSeams&) = delete;
    ScopedShellOpenSeams& operator=(const ScopedShellOpenSeams&) = delete;
    ScopedShellOpenSeams(ScopedShellOpenSeams&&) = delete;
    ScopedShellOpenSeams& operator=(ScopedShellOpenSeams&&) = delete;

private:
    std::optional<ShellOpenSeams> m_previous;
};

/// @brief The reason an elevated S.A.K. gives when the desktop shell could not open @p shown at
///        the user's level (@p why: the shell's own reason).
[[nodiscard]] QString elevatedOpenRefusal(const QString& shown, const QString& why);

/// @brief Open the file or folder @p path with its default action, at the user's level (see
///        ShellOpenSeams). A relative @p path is made absolute against this process's working
///        directory first. The reason, naming the path, when it was refused or not opened; the
///        caller shows it (showOpenFailureLogged). The second form takes the window's show
///        command (SW_*), used when S.A.K. is not elevated.
[[nodiscard]] std::expected<void, QString> openLocalPathInShell(const QString& path);
[[nodiscard]] std::expected<void, QString> openLocalPathInShell(const QString& path,
                                                                int show_command);

/// @brief Open the web address @p url in the default browser, at the user's level (see
///        ShellOpenSeams). Only an http or https address with a host is opened; any other (a
///        file, mailto, a custom protocol handler, no scheme) is refused and logged, and nothing
///        is started. The reason when it was refused or not opened; a refusal or a shell failure
///        is logged without the address's query.
[[nodiscard]] std::expected<void, QString> openWebUrlInShell(const QUrl& url);
/// @brief openWebUrlInShell for an address that must reach the browser exactly as written (the
///        chat page's link): it must parse strictly as http or https, with a host and no user
///        name or password, and then @p exact_url itself, not a re-encoded form, is what the
///        direct open or the desktop shell receives.
[[nodiscard]] std::expected<void, QString> openWebUrlInShell(const QString& exact_url);

/// @brief The longest mail address openMailtoInShell hands the shell, in characters of its encoded
///        form: a mail link from an email with a body or headers past this is refused, not cut.
inline constexpr qsizetype kMaxMailtoUrlChars = 2048;

/// @brief Open the mail address @p url in the default mail program, at the user's level (see
///        ShellOpenSeams). Only a mailto address (the scheme in any case) of at most
///        kMaxMailtoUrlChars encoded characters, whose header fields are all to, cc, bcc,
///        subject or body (in any case), is opened; any other scheme, a longer address, or one
///        with any other header field (attach= and the like) is refused whole and logged by its
///        scheme, length or number of refused fields alone, and nothing is started. The reason
///        when it was refused or not opened.
[[nodiscard]] std::expected<void, QString> openMailtoInShell(const QUrl& url);

/// @brief Open an Explorer window with @p arguments (a folder or UNC path, "/select,<file>", an
///        ms-settings: page), at the user's level (see ShellOpenSeams). explorer.exe is named by
///        its absolute Windows-directory path, never resolved through the search order; unresolved,
///        nothing is started. The reason, naming the arguments, when it was refused or not opened.
[[nodiscard]] std::expected<void, QString> openInExplorer(const QStringList& arguments);

/// @brief Start the program at the absolute path @p program with @p arguments for the user to
///        work in (a browser on its own extensions page), at the user's level (see
///        ShellOpenSeams): startDetachedProgram's rule when not elevated, the desktop shell when
///        elevated. A relative or bare name is refused (it would be resolved through the search
///        order), and nothing is started. The reason, naming the program, when it did not start.
[[nodiscard]] std::expected<void, QString> openProgramForTheUser(const QString& program,
                                                                 const QStringList& arguments);

}  // namespace sak
