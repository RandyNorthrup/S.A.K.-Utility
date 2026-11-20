// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QString>

/// @file browser_bridge.h
/// @brief The browser-control session state machine that lives in the
/// long-lived MCP process (the pipe-server / authority side of the bridge).
///
/// Topology (settled by the design panel): the long-lived MCP process owns the
/// browser state and drives commands; the Chrome-spawned native host is a thin,
/// id-transparent relay; the extension holds the live CDP session. This class
/// is the pure "brain" on the MCP side -- it mints correlation ids, enforces
/// one outstanding op, matches replies single-winner (so a late reply from a
/// timed-out op can never be mis-paired to the next one), and owns the
/// ref_index produced by renderSnapshot so a later act-by-ref resolves in the
/// process that outlives the ephemeral relay. It performs no I/O and knows
/// nothing about named pipes or Chrome, so the whole protocol is unit-testable
/// with JSON frames.
///
/// Refs are bound to tabs. One server serves one MCP client, but several
/// agents can share that client (sub-agents, parallel tasks), each in its own
/// tab. With one index per server, agent B snapshotting its tab replaced agent
/// A's refs -- or worse, carried them onto B's nodes by backendNodeId, which is
/// only unique within one renderer. So the one combined index records, for
/// every ref, the tab its snapshot came from (bridge protocol 2 replies say
/// which tab with a top-level `tabId`), and staleness, DOM-generation baselines
/// and carry-over are all kept per tab. Ref NAMES are global and never reused
/// for the life of the server, so a ref that left the index -- its tab
/// navigated, closed, or was re-snapshotted without that node -- answers
/// "Unknown element ref" instead of naming whatever took its number.
namespace sak::win32mcp::browser {

struct SnapshotView;  // browser_contract.h

class BrowserBridgeSession {
public:
    /// A command frame to send to the extension (via the relay), or a refusal.
    struct Outgoing {
        QJsonObject frame;  ///< The `{type:"command", id, cmd, ...}` frame (valid iff ok).
        bool ok{false};
        QString error;      ///< Why the call was refused (not connected / busy / bad ref).
    };

    /// The outcome of feeding a reply frame back in.
    struct Incoming {
        bool matched{false};   ///< True iff this frame answered the outstanding op.
        bool is_error{false};  ///< True iff the matched reply was an error.
        QString text;          ///< Tool-facing result text (snapshot outline or payload JSON).
        QString error;         ///< Error message when is_error.
        QString image_base64;  ///< Base64 image for a screenshot reply (empty
                               ///< otherwise).
        QString image_mime;    ///< MIME type for image_base64 (e.g. "image/png").
    };

    /// A new relay has connected: this is a fresh browser/CDP session, so any
    /// stored ref_index is from a dead session and is cleared, and any
    /// outstanding op is abandoned. The ref-name high-water mark survives: a
    /// model still holding e7 from before the reconnect must be told it is
    /// unknown, not handed a new node that happens to be numbered 7.
    void onHostConnected();

    /// The relay disconnected (Chrome closed, extension unloaded): no browser is
    /// reachable until a new host connects. Same clearing as onHostConnected.
    void onHostDisconnected();

    /// With several relays -- one per Chrome profile -- a connection arriving or
    /// leaving is not a whole new browser: only the leaving one's tabs lose
    /// their refs (forgetTabs, called with exactly those). This records that the
    /// set of connections changed: whether any remains, and that any op in
    /// flight belonged to the old set. With one profile, a reconnect is
    /// forgetTabs(every tracked tab) plus this, which is onHostConnected.
    void onConnectionsChanged(bool any_connected);

    /// Forget the refs and per-tab state of @p tabs.
    void forgetTabs(const QSet<qint64>& tabs);

    /// Every tab that has refs or per-tab state.
    [[nodiscard]] QSet<qint64> trackedTabs() const;

    /// The DOM may have changed under every tab's refs at once (a CDP detach we
    /// cannot attribute to one tab): mark every tab stale, so act-by-ref is
    /// refused until that tab's next snapshot, and move the session epoch so a
    /// snapshot already in flight cannot install against the old DOM.
    void onDetached();

    [[nodiscard]] bool connected() const { return connected_; }

    /// Record the MCP client's name (`clientInfo.name` from `initialize`), sent
    /// as `client` on every command frame so the extension can title the tab
    /// group it marks this session's tabs with. Sanitized here; an empty result
    /// means unknown, and the field is then omitted.
    void setClientName(const QString& raw);
    [[nodiscard]] const QString& clientName() const { return m_client_name; }

    /// What setClientName keeps of @p raw: printable characters only (no
    /// control, format or line-separator characters, so nothing in it can
    /// break a tab-group title or reorder its text), whitespace collapsed, at
    /// most kMaxClientNameChars. The name comes from whatever client connected,
    /// so it is treated as untrusted text.
    [[nodiscard]] static QString sanitizeClientName(const QString& raw);
    static constexpr int kMaxClientNameChars = 32;

    /// The folder browser_print PDFs and presentation screenshots are saved in.
    /// Production leaves it unset, which means Downloads\SAK-Utility; a test
    /// points it at a temporary folder so nothing lands in a real Downloads.
    void setOutputDirectory(const QString& directory) { m_output_dir = directory; }

    /// Build the command frame for a browser_* tool call, minting and recording
    /// the outstanding correlation id. Refuses (ok == false) when no browser is
    /// connected, an op is already in flight, the snapshot is stale for a
    /// ref-based action, or buildExtensionCommand rejects the arguments.
    [[nodiscard]] Outgoing beginCommand(const QString& tool, const QJsonObject& arguments);

    /// The refusal beginCommand would give this call's arguments -- a stale ref,
    /// or one buildExtensionCommand rejects -- without starting anything. A call
    /// that carries files asks first, so a call refused after its files had gone
    /// cannot leave them stranded in the extension's buffer. Empty when the
    /// arguments are acceptable.
    [[nodiscard]] QString argumentsError(const QString& tool, const QJsonObject& arguments) const;

    /// The command beginCommand would send for these arguments, without
    /// sending it or taking the one slot in flight: how an upload addresses its
    /// pieces to the tab and element its final command will name, before that
    /// command can be begun. Empty when the arguments would be refused.
    [[nodiscard]] QJsonObject previewCommand(const QString& tool,
                                             const QJsonObject& arguments) const;

    /// Build a command frame for an internal command the model never calls:
    /// today, the upload chunks that carry a file's bytes to the extension
    /// before the upload itself names the element to assign them to. It takes
    /// the same connection and one-op-in-flight guarantees as beginCommand and
    /// mints from the same id sequence, but skips contract translation --
    /// there is no tool here, and no ref to resolve, only bytes already read and
    /// bounded by the caller. Not reachable from tools/call: MCP dispatch only
    /// knows the catalog, and @p cmd is never in it.
    [[nodiscard]] Outgoing beginInternalCommand(const QString& cmd, const QJsonObject& payload);

    /// Feed a reply frame from the extension. A frame whose id does not match the
    /// outstanding op is dropped (matched == false) -- this is how a late reply
    /// from a previously timed-out op is discarded rather than mis-paired. On a
    /// match the op is retired and, for a snapshot result, the ref_index is
    /// refreshed.
    [[nodiscard]] Incoming onReply(const QJsonObject& frame);

    [[nodiscard]] bool hasOutstanding() const { return !outstanding_id_.isEmpty(); }
    [[nodiscard]] QString outstandingId() const { return outstanding_id_; }

    /// Abandon the outstanding op (called by the I/O layer on a read timeout). A
    /// subsequent reply carrying the retired id will no longer match. A timed-out
    /// op left the browser in an UNCONFIRMED state -- a click/navigation may have
    /// mutated or navigated the DOM before we gave up waiting -- so refs it could
    /// have touched are now suspect: the tab the command named, or every tab when
    /// it named none (it then acted on whichever tab was current, which this
    /// side cannot know). Fail closed: a fresh snapshot is required before
    /// acting by ref there.
    void retireOutstanding();

    /// Every live ref, `eN -> {backendNodeId, role, name, tabId}`, across tabs.
    [[nodiscard]] const QJsonObject& refIndex() const { return ref_index_; }
    /// True iff any tab's refs are stale.
    [[nodiscard]] bool refIndexStale() const;
    /// True iff @p tab_id has refs that are stale.
    [[nodiscard]] bool tabStale(qint64 tab_id) const;
    /// The largest ref number ever issued by this session (0 before the first).
    [[nodiscard]] qint64 highestRefIssued() const { return m_ref_high_water; }

private:
    // What one tab's refs are valid against. The baseline is that tab's DOM
    // generation when its refs were captured; a reply reporting another
    // generation for the tab means the page changed underneath them.
    struct TabRefState {
        bool stale{false};
        quint64 dom_epoch{0};
        bool have_dom_epoch{false};
        // The tab's snapshots, numbered from 1, and a digest of the last one's
        // outline as shown (with the options it was shown under): what
        // browser_snapshot's if_changed compares against.
        int snapshot_seq{0};
        QByteArray outline_digest;
        int element_count{0};
    };

    // What the session recorded about the op a matched reply answers, taken
    // from the outstanding_* members as the op is retired.
    struct SentCommand {
        QString cmd;
        quint64 epoch{0};
        qint64 tab{0};
        QString tool;
        QJsonObject args;
    };

    // A snapshot just installed for a tab, for showing it: the refs carried
    // from the tab's previous snapshot, and whether the tab had a snapshot of
    // this same document to compare with.
    struct InstalledSnapshot {
        qint64 tab{0};
        QSet<QString> known;
        bool had_baseline{false};
    };

    static Outgoing refuse(const QString& reason);
    // Returns the tab a snapshot reply was installed under, or 0 when nothing
    // was installed (not a snapshot, failed, or refused).
    qint64 fillResult(const SentCommand& sent, const QJsonObject& frame, Incoming& incoming);
    // Install a snapshot's refs and show it as the tool that asked wanted it:
    // whole, under browser_snapshot's options, or as a find's matches.
    qint64 fillSnapshotResult(quint64 sent_epoch,
                              const QString& sent_tool,
                              const QJsonObject& sent_args,
                              const QJsonObject& frame,
                              Incoming& incoming);
    // The tab a snapshot reply may install refs for, or 0 (with @p incoming
    // filled) when the session moved underneath it or the reply names no tab.
    qint64 snapshotReplyTab(quint64 sent_epoch, const QJsonObject& frame, Incoming& incoming);
    // Show an installed snapshot as browser_snapshot asked: whole or under its
    // options, or as unchanged since an earlier snapshot of the tab.
    qint64 fillOutlineResult(const InstalledSnapshot& installed,
                             SnapshotView& view,
                             const QJsonObject& sent_args,
                             Incoming& incoming);
    // An action's reply that carries the snapshot it was asked to end with: the
    // action's JSON, then the snapshot, whose refs are installed for the tab.
    qint64 fillActionSnapshotResult(quint64 sent_epoch,
                                    const QJsonObject& frame,
                                    Incoming& incoming);
    // Install @p capture as @p tab's refs, carrying the refs its nodes already
    // had. @p known receives the refs carried, @p had_baseline whether the tab
    // had a snapshot of this same document to compare with.
    SnapshotView installSnapshot(const QJsonObject& capture,
                                 qint64 tab,
                                 QSet<QString>* known,
                                 bool* had_baseline);
    // Record @p shown as the tab's latest snapshot; returns the number of the
    // snapshot it repeats exactly, or 0.
    int recordSnapshot(qint64 tab, const QString& shown, int element_count);
    // Page and check a read reply against what browser_read asked for.
    static void fillReadResult(const QJsonObject& frame,
                               const QJsonObject& sent_args,
                               Incoming& incoming);
    static void fillGenericResult(const QJsonObject& frame, Incoming& incoming);
    // A view or zoom goes to the client as an image; a presentation is written
    // to a file and only its path goes back.
    void fillScreenshotResult(const QJsonObject& payload,
                              const QJsonObject& sent_args,
                              Incoming& incoming) const;
    void saveScreenshot(const QByteArray& png,
                        const QJsonObject& payload,
                        Incoming& incoming) const;
    void fillPrintResult(const QJsonObject& payload, Incoming& incoming) const;
    // Where saved files go: output_dir_ when set, else Downloads\SAK-Utility.
    [[nodiscard]] QString outputDirectory() const;
    // Invalidate refs a command's own effect made meaningless: a navigation
    // marks its tab stale, a closed or released tab loses its refs.
    void applyCommandEffect(const QString& sent_cmd, qint64 sent_tab, const QJsonObject& frame);
    // Detect an EXTERNAL DOM change (user navigation / CDP detach) reported by
    // the extension via a per-reply tabId + domEpoch: a fresh snapshot
    // re-baselines that tab; any later reply carrying a different epoch for the
    // tab means its refs are stale.
    void reconcileDomEpoch(const QString& sent_cmd, qint64 installed_tab, const QJsonObject& frame);
    // The reply carried no domEpoch: a tab with a baseline that drops it, or a
    // tab-scoped reply that cannot be placed on a tab, fails closed.
    void reconcileMissingDomEpoch(const QString& sent_cmd, qint64 tab, const QJsonObject& frame);
    // Drop every ref bound to a tab the reply's goneTabIds says this session no
    // longer holds.
    void dropGoneTabs(const QJsonObject& frame);
    void markTabStale(qint64 tab_id);
    void markAllStale();
    // The state for @p tab_id, created clean on first use -- the one place a tab
    // starts being tracked, so no lookup elsewhere has to default-construct one.
    TabRefState& trackTab(qint64 tab_id);
    // Remove the refs bound to @p tab_id, keeping its state (a re-snapshot).
    void eraseTabRefs(qint64 tab_id);
    // Remove the refs AND the state: the tab is no longer this session's.
    void dropTab(qint64 tab_id);
    void clearRefs();
    // Refuse an act-by-ref whose ref (or drag's to_ref) is bound to a stale
    // tab. Empty when the call may proceed.
    [[nodiscard]] QString staleRefError(const QJsonObject& arguments) const;

    bool connected_{false};
    quint64 counter_{0};
    QHash<qint64, TabRefState> m_tabs;
    // Every ref number issued since this object was created. Never lowered --
    // not by a reconnect, not by a navigation -- because it is what keeps a ref
    // name from ever being reused for a different node.
    qint64 m_ref_high_water{0};
    QString m_client_name;
    QString m_output_dir;
    // Bumped whenever the browser/DOM identity changes underneath an in-flight op
    // (host connect, host disconnect, CDP detach). A command records the epoch it
    // was issued under; a reply that arrives after the epoch moved cannot install
    // snapshot state, so a snapshot captured against a now-dead DOM is not
    // trusted.
    quint64 session_epoch_{0};
    quint64 outstanding_epoch_{0};
    QString outstanding_id_;
    // The cmd the session authoritatively sent for the outstanding op. State
    // mutations (snapshot install, navigation invalidation) branch on THIS, never
    // on the reply frame's self-declared cmd, which is untrusted
    // (web-page-derived).
    QString outstanding_cmd_;
    // The tab_id the outstanding command was sent with, 0 when it named none.
    qint64 m_outstanding_tab_id{0};
    // The tool and arguments of the outstanding call, kept for the tools whose
    // reply is shaped by what they asked: find, snapshot and read.
    QString m_outstanding_tool;
    QJsonObject m_outstanding_args;
    QJsonObject ref_index_;
};

}  // namespace sak::win32mcp::browser
