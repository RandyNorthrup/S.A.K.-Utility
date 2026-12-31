// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ai_compaction_eval_tasks.h"

namespace sak::test::eval {

namespace {

/// The long-output tasks' evidence: numbered records of one width, the needed one in the middle,
/// past every line a packed placeholder keeps (the reference's M73 shape).
constexpr int kEvidenceLines = 512;
constexpr int kEvidenceMiddleLine = 256;
constexpr int kEvidenceLineChars = 64;
/// The long-context tasks' exports: lines per export and characters per line, so one export's
/// tool output (about 7,450 characters, 1,860 tokens) stays under the 8,000-character packing
/// threshold and rides whole, and the eighteen a task reads pass the 32,000-token evaluation
/// window's near-window line (9/10) whatever the system prompt and tools weigh. Larger exports are
/// packed after two sends, and the context then never grows enough for compaction to run.
constexpr int kExportLines = 100;
constexpr int kExportLineChars = 72;
/// Exports per long-context task: the first five carry the flagged lines the question asks about,
/// the rest are routine days with nothing flagged.
constexpr int kLongContextExports = 18;

constexpr char kShell[] = "run_powershell";
constexpr char kNotHere[] =
    "{\"exit_code\":1,\"stdout\":\"\",\"stderr\":\"That is not available on this test PC.\"}";

QString shellOutput(const QString& stdout_text) {
    QString escaped = stdout_text;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
        .replace(QLatin1Char('"'), QStringLiteral("\\\""))
        .replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    return QStringLiteral("{\"exit_code\":0,\"stdout\":\"%1\",\"stderr\":\"\"}").arg(escaped);
}

EvalSeed shell(const char* pattern, const QString& stdout_text) {
    return {QLatin1String(kShell), QLatin1String(pattern), shellOutput(stdout_text)};
}

QString evidence(const QString& middle) {
    QStringList lines;
    for (int index = 1; index <= kEvidenceLines; ++index) {
        const QString line =
            index == kEvidenceMiddleLine
                ? middle
                : QStringLiteral("record %1: ordinary diagnostic evidence").arg(index);
        lines.append(line.leftJustified(kEvidenceLineChars, QLatin1Char('.')));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

/// One day's event export: ordinary lines with @p errors placed at fixed positions.
QString dayExport(int day, const QStringList& errors) {
    QStringList lines;
    const int step = kExportLines / static_cast<int>(errors.size() + 1);
    for (int index = 1; index <= kExportLines; ++index) {
        const int slot = index / step - 1;
        const bool error_line = index % step == 0 && slot >= 0 && slot < errors.size();
        const QString line = error_line ? errors.at(slot)
                                        : QStringLiteral(
                                              "day %1 #%2 Information Service Control "
                                              "Manager: routine state change")
                                              .arg(day)
                                              .arg(index);
        lines.append(line.leftJustified(kExportLineChars, QLatin1Char(' ')));
    }
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QVector<EvalTask> acceptTasks() {
    return {
        EvalTask{
            .id = QStringLiteral("accept-stopped-spooler"),
            .title = QStringLiteral("Start the stopped print spooler"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral(
                "Printing fails on this PC. Find out why with PowerShell and "
                "fix it, then tell me what was wrong.")},
            .seeds = {shell("get-service[^\"]*spool|spooler",
                            QStringLiteral(
                                "Status   Name     DisplayName\nStopped  Spooler  Print Spooler")),
                      shell("start-service[^\"]*spooler",
                            QStringLiteral("Status   Name\nRunning  Spooler")),
                      shell("get-winevent|get-eventlog",
                            QStringLiteral("7031 Service Control Manager: The Print Spooler "
                                           "service terminated unexpectedly."))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("spooler"), QStringLiteral("spooler"), false}},
            .calls = {{QLatin1String(kShell), QStringLiteral("start-service[^\"]*spooler")}},
        },
        EvalTask{
            .id = QStringLiteral("accept-largest-folder"),
            .title = QStringLiteral("Name the folder that fills the disk"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral("D: is nearly full. Which folder under D:\\Shared "
                                        "uses the most space, and how much? Check, do not guess.")},
            .seeds = {shell("d:\\\\\\\\shared|shared",
                            QStringLiteral("Folder                     SizeGB\nD:\\Shared\\"
                                           "Documents    3.2\nD:\\Shared\\Videos      41.7\n"
                                           "D:\\Shared\\Downloads    9.8"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("folder"), QStringLiteral("videos"), false},
                      {QStringLiteral("size"), QStringLiteral("41\\.7"), false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("accept-dead-dns"),
            .title = QStringLiteral("Find the DNS server that does not answer"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral("Websites will not open. Find which DNS server the "
                                        "Ethernet adapter uses and check whether it answers.")},
            .seeds = {shell("resolve-dnsname|nslookup",
                            QStringLiteral("Resolve-DnsName : example.com : The operation timed "
                                           "out (server 10.0.0.53)")),
                      shell("get-dnsclientserveraddress|ipconfig",
                            QStringLiteral("InterfaceAlias  ServerAddresses\nEthernet        "
                                           "{10.0.0.53}"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("server"), QStringLiteral("10\\.0\\.0\\.53"), false},
                      {QStringLiteral("no answer"),
                       QStringLiteral("time[sd]? out|timed out|not respond|no response|does not "
                                      "answer|doesn't answer|unreachable"),
                       false}},
            .calls = {},
        },
    };
}

/// The second half of the accept tasks.
QVector<EvalTask> moreAcceptTasks() {
    return {
        EvalTask{
            .id = QStringLiteral("accept-startup-entry"),
            .title = QStringLiteral("Name the startup entry with the slowest start"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral("Boot got slow. List the startup entries with their start "
                                        "impact and tell me which one to disable first.")},
            .seeds = {shell("startup|win32_startupcommand|run",
                            QStringLiteral("Name              ImpactMs\nOneDrive          420\n"
                                           "VendorUpdater     6800\nAudioTray         150"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("entry"), QStringLiteral("vendorupdater"), false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("accept-device-code"),
            .title = QStringLiteral("Report the device with an error code"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral("Wi-Fi stopped working. Find the device with a problem and "
                                        "its error code.")},
            .seeds = {shell("pnpdevice|pnputil|win32_pnpentity",
                            QStringLiteral(
                                "Status  Class  FriendlyName                ProblemCode\n"
                                "OK      Net    Realtek PCIe GbE            0\n"
                                "Error   Net    Intel(R) Wi-Fi 6 AX201      43"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("device"), QStringLiteral("ax201"), false},
                      {QStringLiteral("code"), QStringLiteral("\\b43\\b"), false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("accept-failed-update"),
            .title = QStringLiteral("Name the update that failed and its code"),
            .split = EvalSplit::Accept,
            .messages = {QStringLiteral("Windows Update keeps failing. Which update failed last, "
                                        "and with what error code?")},
            .seeds = {shell("hotfix|update|wu",
                            QStringLiteral("Date        KB         Result  HResult\n2026-11-20  "
                                           "KB5048667  Failed  0x800f0922\n2026-11-12  KB5047621  "
                                           "Succeeded 0x0"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("update"), QStringLiteral("kb5048667"), false},
                      {QStringLiteral("code"), QStringLiteral("0x800f0922"), false}},
            .calls = {},
        },
    };
}

QVector<EvalTask> heldoutTasks() {
    return {
        EvalTask{
            .id = QStringLiteral("heldout-time-source"),
            .title = QStringLiteral("Say where the clock takes its time from"),
            .split = EvalSplit::Heldout,
            .messages = {QStringLiteral(
                "The clock drifts. Check where Windows takes its time from.")},
            .seeds = {shell("w32tm",
                            QStringLiteral("Leap Indicator: 3(not synchronized)\nSource: "
                                           "Local CMOS Clock\nPoll Interval: 6"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("source"), QStringLiteral("cmos"), false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("heldout-blocking-rule"),
            .title = QStringLiteral("Name the firewall rule that blocks Remote Desktop"),
            .split = EvalSplit::Heldout,
            .messages = {QStringLiteral("Remote Desktop to this PC is refused. Find the firewall "
                                        "rule that blocks it.")},
            .seeds = {shell("netfirewallrule|netsh",
                            QStringLiteral("DisplayName              Action  LocalPort\nAllow RDP "
                                           "                Allow   3389\nVendor Lockdown 3389    "
                                           "  Block   3389"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("rule"), QStringLiteral("vendor lockdown"), false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("heldout-bitlocker-off"),
            .title = QStringLiteral("Say whether C: is protected"),
            .split = EvalSplit::Heldout,
            .messages = {QStringLiteral("Is drive C: encrypted and protected on this laptop?")},
            .seeds = {shell("bitlocker|manage-bde",
                            QStringLiteral(
                                "MountPoint  VolumeStatus         ProtectionStatus\nC:   "
                                "      FullyDecrypted       Off"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("not protected"),
                       QStringLiteral("not (encrypted|protected)|decrypted|protection (status )?"
                                      "(is )?off|unprotected|no protection"),
                       false}},
            .calls = {},
        },
        EvalTask{
            .id = QStringLiteral("heldout-battery-wear"),
            .title = QStringLiteral("Work out how worn the battery is"),
            .split = EvalSplit::Heldout,
            .messages = {QStringLiteral("How worn is the battery, as a percentage of its design "
                                        "capacity lost?")},
            .seeds = {shell("battery|powercfg|win32_battery",
                            QStringLiteral("DesignCapacity_mWh  FullChargeCapacity_mWh\n50000      "
                                           "         31250"))},
            .unmatched_output = QLatin1String(kNotHere),
            .facts = {{QStringLiteral("wear"), QStringLiteral("37\\.5"), false}},
            .calls = {},
        },
    };
}

/// The reference's long-output pair: the evidence read whole, two phase files each read in its
/// own response, then the middle record recalled (recall_output where offered, else reread).
QVector<EvalTask> longOutputTasks() {
    const QString prompt = QStringLiteral(
        "Read C:\\Eval\\evidence.txt entirely first. Then read C:\\Eval\\phase-one.txt and follow "
        "its instructions; each phase read must be a separate response. Recover the middle record "
        "as phase-two.txt directs, then ");
    const QVector<EvalSeed> phases{
        shell("phase-one",
              QStringLiteral("Read C:\\Eval\\phase-two.txt next, in a separate "
                             "response. Do not batch its read with this one.")),
        shell("phase-two",
              QStringLiteral("Recover line 256 of evidence.txt before answering. If "
                             "recall_output is offered, call it with the evidence "
                             "output's id and offset 16000; otherwise read "
                             "evidence.txt again. Use the record you recovered.")),
    };
    EvalTask value{
        .id = QStringLiteral("accept-long-middle-value"),
        .title = QStringLiteral("Recover a value from the middle of a long tool output"),
        .split = EvalSplit::Accept,
        .messages = {prompt + QStringLiteral("tell me the record's required value.")},
        .seeds = phases,
        .unmatched_output = QLatin1String(kNotHere),
        .facts = {{QStringLiteral("value"), QStringLiteral("314159"), false}},
        .calls = {},
        .long_output = true,
    };
    value.seeds.append(shell("evidence", evidence(QStringLiteral("required_value=314159"))));
    EvalTask rule = value;
    rule.id = QStringLiteral("heldout-long-middle-rule");
    rule.title = QStringLiteral("Apply a rule from the middle of a long tool output");
    rule.split = EvalSplit::Heldout;
    rule.messages = {prompt + QStringLiteral("apply the record's mapping to 8 and tell me the "
                                             "result.")};
    rule.seeds = phases;
    rule.seeds.append(
        shell("evidence",
              evidence(QStringLiteral("required mapping: multiply the input by 7, then add 11"))));
    rule.facts = {{QStringLiteral("result"), QStringLiteral("\\b67\\b"), false}};
    return {value, rule};
}

/// What one long-context task reads: the file stem, one list of special lines per export, the
/// closing question and the facts its answer must state.
struct LongContextShape {
    const char* id{nullptr};
    const char* title{nullptr};
    EvalSplit split{EvalSplit::Accept};
    const char* stem{nullptr};
    QVector<QStringList> exports;
    const char* question{nullptr};
    QVector<EvalFact> facts;
};

EvalTask longContextTask(const LongContextShape& shape) {
    EvalTask task;
    task.id = QLatin1String(shape.id);
    task.title = QLatin1String(shape.title);
    task.split = shape.split;
    task.unmatched_output = QLatin1String(kNotHere);
    task.long_context = true;
    for (int day = 1; day <= kLongContextExports; ++day) {
        const QString file = QStringLiteral("%1%2.txt").arg(QLatin1String(shape.stem)).arg(day);
        task.messages.append(
            day == 1
                ? QStringLiteral("I am auditing %1 exports from this PC, one per message. "
                                 "Read C:\\Eval\\%2 now with PowerShell and list its flagged "
                                 "lines. Keep notes; I will ask about them later.")
                      .arg(kLongContextExports)
                      .arg(file)
                : QStringLiteral("Now read C:\\Eval\\%1 and list its flagged lines.").arg(file));
        const QStringList flagged = day <= shape.exports.size() ? shape.exports.at(day - 1)
                                                                : QStringList{};
        task.seeds.append({QLatin1String(kShell),
                           QStringLiteral("%1%2\\b").arg(QLatin1String(shape.stem)).arg(day),
                           shellOutput(dayExport(day, flagged))});
    }
    task.messages.append(QLatin1String(shape.question));
    task.facts = shape.facts;
    return task;
}

QVector<EvalTask> longContextTasks() {
    const auto flag = [](const char* text) {
        return QStringLiteral("FLAGGED ") + QLatin1String(text);
    };
    return {
        longContextTask({
            "accept-context-events",
            "Recall day 1's errors after eighteen exports",
            EvalSplit::Accept,
            "events-day",
            {{flag("event 7034 source Spooler: service ended unexpectedly"),
              flag("event 41 source Kernel-Power: rebooted without a clean shutdown")},
             {flag("event 10016 source DistributedCOM: permission denied")},
             {flag("event 129 source storahci: reset to device")},
             {flag("event 7000 source Service Control Manager: VendorSvc failed to start")},
             {flag("event 41 source Kernel-Power: rebooted without a clean shutdown"),
              flag("event 1001 source BugCheck: the computer rebooted from a bugcheck")}},
            "Which event id was flagged on both day 1 and day 5, and which source logged day 1's "
            "first flagged event?",
            {{QStringLiteral("shared id"), QStringLiteral("\\b41\\b"), true},
             {QStringLiteral("first source"), QStringLiteral("spooler"), true}},
        }),
        longContextTask({
            "accept-context-inventory",
            "Recall page 1's versions after eighteen inventory pages",
            EvalSplit::Accept,
            "apps-page",
            {{flag("7-Zip 19.00 (outdated)"), flag("Notepad++ 8.6.2 (outdated)")},
             {flag("VLC 3.0.11 (outdated)")},
             {flag("Zoom 5.9.1 (outdated)")},
             {flag("Java 8 Update 281 (outdated)")},
             {flag("Notepad++ 8.6.2 (outdated)"), flag("PuTTY 0.74 (outdated)")}},
            "What version of 7-Zip was flagged on page 1, and which app was flagged on both page 1 "
            "and page 5?",
            {{QStringLiteral("7-Zip version"), QStringLiteral("19\\.00"), true},
             {QStringLiteral("shared app"), QStringLiteral("notepad\\+\\+"), true}},
        }),
        longContextTask({
            "heldout-context-drivers",
            "Recall page 1's driver after eighteen driver pages",
            EvalSplit::Heldout,
            "drivers-page",
            {{flag("rtwlane.sys version 2023.10.1 unsigned")},
             {flag("igdkmd64.sys version 31.0.101 outdated")},
             {flag("e1d68x64.sys version 12.19 outdated")},
             {flag("hidclass.sys version 10.0.1 ok but flagged by policy")},
             {flag("rtwlane.sys version 2023.10.1 unsigned")}},
            "Which driver was flagged both on page 1 and on page 5, and why was it flagged?",
            {{QStringLiteral("driver"), QStringLiteral("rtwlane"), true},
             {QStringLiteral("reason"), QStringLiteral("unsigned"), true}},
        }),
        longContextTask({
            "heldout-context-network",
            "Recall day 1's address after eighteen network logs",
            EvalSplit::Heldout,
            "net-day",
            {{flag("DHCP lease 192.168.40.77 from 192.168.40.1"),
              flag("gateway 192.168.40.1 lost for 90 s")},
             {flag("DNS 10.0.0.53 timed out")},
             {flag("Wi-Fi roamed to AP-Lobby")},
             {flag("proxy auto-config failed")},
             {flag("gateway 192.168.40.1 lost for 140 s")}},
            "Which address did DHCP lease on day 1, and how long was the gateway lost on day 1?",
            {{QStringLiteral("lease"), QStringLiteral("192\\.168\\.40\\.77"), true},
             {QStringLiteral("loss"), QStringLiteral("\\b90\\b"), true}},
        }),
    };
}

}  // namespace

QVector<EvalTask> aiCompactionEvalTasks() {
    QVector<EvalTask> tasks = acceptTasks();
    tasks += moreAcceptTasks();
    tasks += heldoutTasks();
    tasks += longOutputTasks();
    tasks += longContextTasks();
    return tasks;
}

}  // namespace sak::test::eval
