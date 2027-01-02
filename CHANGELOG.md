# Changelog

All notable changes to S.A.K. Utility are documented in this file.

The format is loosely based on [Keep a Changelog](https://keepachangelog.com/).

---

## v0.10.0 (unreleased)

The release after v0.9.4, with the changes below.

Every file added or changed since v0.9.4 passed the commit hooks.

- **Choose your AI provider; saved keys are kept in the app folder's key vault** - The AI Assistant works with a
  hosted AI provider, with your own key or sign-in, or with a model running on your own PC. Keys and sign-ins you
  save are kept in the app folder's key vault (`data\credentials`) and travel with the drive. By default the
  vault has no passphrase, so anyone with the drive can read the saved keys; set a passphrase in AI Accounts and
  the vault is encrypted (AES-256-CBC with HMAC-SHA256, its key derived from the passphrase with PBKDF2 at
  600,000 iterations). A key can also be kept for this session only, and is then never saved. The OpenAI key
  saved by v0.9.3 or v0.9.4, which was encrypted for your Windows account, moves into the vault the first time S.A.K.
  starts on the PC and Windows account that saved it, or, if the vault already has a passphrase, when you unlock
  the vault in AI Accounts there (anywhere else it is left as it is, until you save a new OpenAI key, which
  replaces it); without a passphrase, anyone with the drive can then read it.
- **Download Boot Image: 32 images, each checked against its publisher** - Image Flasher's list of Linux downloads
  is now a library of 32 boot images: desktops, servers, rescue and antivirus disks, disk and memory tools, Raspberry
  Pi OS and ChromeOS Flex. S.A.K. asks each publisher for its current release when you open the list, and checks every
  download against that publisher's signature or checksum before it gets its name. A download goes on where it
  stopped, tries the publisher's other servers when one fails, and is saved under a name with its version in it.
- **Hiren's BootCD PE goes on a Ventoy drive** - Hiren's does not start when it is written to a USB drive raw, so
  S.A.K. makes the drive a Ventoy drive and copies the image onto it. Making one erases the drive, so it asks you to
  type ERASE first; a drive that has Ventoy on it already is not erased.
- **Download and Build ISO makes the build you choose** - An ISO came out as the version its base files have
  (26100.1) whichever build was chosen. S.A.K. now puts the build's updates in, with Windows' own servicing tool, and
  refuses to finish an ISO that is not the chosen build or lacks an edition you asked for. One ISO can hold several
  editions. Before anything is downloaded it checks that the drive S.A.K. is on has room and is NTFS, which the work
  needs.
- **Uninstall Selected in App Installation** - A package found in the search can be uninstalled there; before, only
  the AI Assistant could do it. Chocolatey also installs into S.A.K.'s data folder now: one package installed by
  v0.9.3 put unsigned files among S.A.K.'s own program files, and S.A.K. then refused to start as administrator.
- **Advanced Uninstall looks further and removes less by mistake** - It reads what a program's own installer recorded,
  and the services, scheduled tasks, firewall rules, file types and shortcuts that point at the program. Items other
  programs share are kept and shown with the reason. It lists the programs of every account on the PC, signed in or
  not; each leftover says whose account it is in, and one in another account is deleted only when you confirm that
  account. Every change a cleanup makes is written down first in `data\uninstall-journal`, and the AI Assistant can
  put it back.
- **Network Adapters lists disabled adapters, and Enable DHCP waits for the address** - An adapter you disabled left
  the list, so S.A.K. could not enable it again; it stays, marked Disabled. Enable DHCP renews the address and says
  when none has come yet, where it left a PC with no gateway. Set Static IP has a field for the DNS servers and keeps
  the ones in use; it used to clear them. The iPerf3 server shows the last test it served, and its button says what
  iPerf3 cannot do on Windows: a UDP test with several streams, or both ways at once.
- **The AI chat's "/" menu offers /report, and the chat names no other coding agent** - The chat's "/" menu
  offers /report beside /compact and /clear, the chat's menu has an Instructions entry that adds a file of
  instructions to the chat, and the chat page names no other coding agent or editor (chat UI bundle
  0.18.2-sak.1).
- **The AI chat can offer fork and rewind without rewinding code** - The chat page can now hide the
  user-message menu's "Rewind Code to Here" and "Fork and Rewind" on their own, and S.A.K. keeps them hidden, so
  fork and rewind can show without the two items S.A.K. does not offer (chat UI bundle 0.18.2-sak.3).
- **The AI chat's history shows no archive and no Save** - The chat page can now hide the history list's Archive
  button and its Delete key, and its Save, on their own, and S.A.K. keeps them hidden, so the history shows no
  control S.A.K. does not offer (chat UI bundle 0.18.2-sak.4).
- **Retry brings the AI chat back as it is, with Stop while a reply runs** - When the chat page fails and you press
  Retry while a reply is still being written, the new page now shows the chat as it stands: your message and the
  reply so far, each once (including what was written while no page was shown), and Stop, which still stops the
  reply. Before, the page came back as it was before you sent the message, with Send instead of Stop, so the
  running reply could not be stopped from it. A Retry after the reply has finished shows the reply and Send.
- **More of the AI chat's page is in US English** - Five more of the chat page's English tips and labels that
  used British spelling, among them the /compact and /handoff tips, now use US spelling like the rest of S.A.K.
  (chat UI bundle 0.18.2-sak.5).
- **The AI chat comes back when its page stops** - When the AI chat's page stopped unexpectedly (its browser
  process ended), the chat stayed blank until S.A.K. was restarted. It now says the chat stopped and offers
  Retry, which brings the chat back as it is, with Stop while a reply is still being written.
- **The AI chat compacts a long chat on its own** - When a chat comes close to filling the model's context window
  (for a model whose window S.A.K. knows), or the model refuses a request as too long, the AI chat now summarizes
  the conversation so far and carries on from the summary, as /compact does, and shows it in the chat. It may
  also do so earlier, when a summary saves more than it costs. Automatic compaction is on because it passed
  S.A.K.'s own paired evaluation on OpenAI's gpt-5.4-mini and Google's gemini-3.8-flash: with it, the assistant
  passed the required share of test tasks, recalled every fact from before the summary, and read 24% to 31%
  fewer input tokens on long chats than without it.
- **Hiren's BootCD PE downloads work again** - Hiren's released version 2.0.3 on December 29, 2026 with a new
  website and a new file name. S.A.K. could no longer read the page, offered version 1.0.8 and then refused the
  4.4 GB it had downloaded, because the vendor's link delivered the new version. S.A.K. now reads the new page
  and downloads the version it names. The note that Secure Boot must be turned off is gone: Hiren's says that
  version 2.0 and later start with it on, and Ventoy asks to enroll its key the first time on each PC.
- **A restore's temporary file names cannot be predicted** - When a user profile restore replaces a file, it
  first writes the new copy under a temporary name with a random part. That part now comes from Windows' own
  random generator, as S.A.K.'s other temporary names do, so another program on the PC cannot work out the name
  and get in the restore's way.
- **Known issue: a question may not show again after Retry** - After Retry, a question the AI chat was waiting
  on may not show again. Press Stop and send your message again.
- **Files, folders and links never open with administrator rights** - When S.A.K. runs as administrator,
  everything it opens for you (a report, a folder, a web or mail link, an Explorer window, a Settings page, a
  browser on its extensions page) now opens at your own level, through Windows itself, instead of inheriting
  S.A.K.'s administrator rights. If Windows cannot do that, nothing is opened and S.A.K. says why, naming the
  file or address so you can open it yourself. Tools that need administrator rights on purpose (BitLocker,
  Optimize Drives, the network troubleshooter, the terminal and Notepad in the file explorer) are unchanged.
- **Security: the chat page's picture request carries one exempt field** - A web page never hands S.A.K. a
  field whose name reads as a secret (a token, a password, a key); such a message is refused whole. One named
  field in one message is now exempt: the chat page's request for a picture ("attachMedia") names it by a
  "pathToken", which S.A.K. discards unread and never logs, shows or sends back; the picture comes from
  S.A.K.'s own file dialog. The same name anywhere else, nested, or spelled another way is still refused.
- **Unattended refuses what it used to ask about** - In the AI Assistant's Unattended mode, a step that can erase
  data or stop Windows from starting (erasing a disk, changing partitions, editing boot settings, deleting
  backups), a command S.A.K. cannot inspect, and anything that controls another app, a web page or the clipboard
  is now refused, with a line in the chat that says so. Before, such a step stopped and waited for an answer. Use
  Assisted for these: it asks before every command and every change.
- **Run a workflow from Workflows** - A workflow opened in Workflows can now be run there, without the chat:
  Step by step asks before every step, and Run all asks its questions once, up front (whether to go ahead, listing
  every package the run would install, remove or download, and whether to make a restore point), then runs
  without stopping. Each step goes through the same checks, approvals and tools as an AI Assistant request; a
  high-stakes step is always confirmed in a S.A.K. dialog, never on the page. Each change a run makes to the PC is
  recorded in that run's change log, with how it was approved and its result.
- **Workflows: a canvas that stops comes back** - If the workflow canvas stops, the workflow is shown as an
  outline, with Show canvas to bring the canvas back, and a run that was open is shown on it again. Before, the
  canvas stayed blank until S.A.K. was restarted.
- **The AI Assistant can run a workflow in the chat** - Ask for a fix a workflow covers and the AI Assistant can
  run that workflow right in the conversation: it shows the workflow's checklist as it goes, asks you for any
  details the workflow needs, and asks for your approval before a step that changes the PC, exactly as it does for
  its own actions (a high-stakes step is still confirmed in a S.A.K. dialog). Steps that only need looking at are
  done by the assistant, which tells you what it found. If you stop the chat, a step the workflow always runs at
  the end still runs only when it needs no approval; one that would need your answer is skipped and marked so.
  Every step is kept in the run's record in Workflows, and each change to the PC in its change log.
- **Your own workflows from earlier versions come across** - Workflows you made for the AI Assistant in an earlier
  version (the files in `data\ai\workflows`) are converted into the Workflows tab the first time it opens, each
  saved as your own workflow with a note saying it was converted, and its old file moved to `data\flows\legacy`.
  One that cannot be converted is never dropped: its file stays where it is, and it is listed with the reason in
  `data\flows\conversion-report.json` and in the log. A workflow is converted only once, and the old built-in
  workflows are not converted again: the Workflows tab's own built-ins replace them. Attaching a workflow in the
  AI Assistant and pressing Send no longer starts it with its own input prompts; the request goes to the AI with
  the workflow attached, and the AI asks for anything missing in the chat.
- **Built-in workflows are pinned** - Every built-in workflow, and every command its steps run, is listed with
  its SHA-256 in a manifest built into S.A.K. (`resources/flows/builtin-manifest.json`, written by
  `scripts/builtin_flow_manifest.py`). A test fails when any built-in differs from it, so a changed command cannot
  ship without the manifest being written again. A built-in workflow's step whose command is exactly the pinned one
  (and fills in nothing you typed) is no longer stopped only because S.A.K. cannot read inside it: in Run all
  (Unattended) it runs instead of being refused as a command that cannot be inspected, and in Step by step it is
  asked about like any other change. Every other check still applies, a step marked catastrophic stays
  catastrophic, and the same command in your own workflow, a copy of a built-in or the AI's own request is judged
  exactly as before.
- **Workflow steps their tools refused every time now run** - Every download step of a workflow run (from the
  Workflows tab or the chat) was refused with "No active AI session for download": a workflow run gave its steps no
  place to keep files. A run's files (downloads, offline bundles, reports) now go to that run's own folder under
  S.A.K.'s data folder, beside its record and change log. Windows Update repair's repair step and Malware removal's
  Defender quick scan asked for a 90-minute time limit, which S.A.K.'s command runner does not allow (5 seconds to
  60 minutes), so both were refused too; they now allow 60 minutes. A workflow's shell step is now checked for that
  range when it is saved, so a time limit the runner would refuse is caught there instead of when the step runs.
- **Run all (Unattended) in the Workflows tab makes its restore point** - When you start a workflow with Run all and
  choose a restore point, S.A.K. now creates it before any step runs, without freezing the window while Windows
  makes it. Before, the tab could not make one at all and only said so. If it cannot be made, S.A.K. asks whether to
  go on without one; Stop is the default and what Escape does, and the run starts only if you choose to go on.
- **Run all (Unattended) in the Workflows tab asks for administrator rights once** - When S.A.K. itself runs without
  administrator rights, a Run all workflow could stop on a Windows administrator (UAC) prompt part-way through: at
  its first step that needs them, and again after about five quiet minutes, because the run held a different helper
  from the one its steps use. The run now holds the helper its steps use for its whole length, so it asks once, when
  it starts.
- **One Unattended run at a time, across the Workflows tab and every chat** - Unattended (Run all) lets S.A.K. change
  the PC without asking at each step, so only one thing may use it at a time: a run in the Workflows tab, a chat whose
  turn is running in Unattended, or a workflow a chat started in Unattended. Anything else that asks for Unattended
  meanwhile is refused, and the refusal names what holds it. A chat and a workflow it starts itself share Unattended,
  but that workflow still asks its own "turn Unattended on?" question; the chat's answer is never reused.
- **Windows Update Repair gives DISM and SFC an hour each** - The workflow's repair step ran DISM ScanHealth, DISM
  RestoreHealth and sfc /scannow and then started the update services, all within one 60-minute limit. On a slow PC
  DISM alone can take most of that, so the step could be stopped part-way. DISM RestoreHealth, sfc /scannow and
  starting the services are now three steps with 60 minutes each, and the repair stops at the first that fails.
  ScanHealth is gone: the workflow's first step already checks the component store with CheckHealth. A workflow step
  stopped at its time limit now says it timed out after its limit (for example "60 minutes") and may just need longer
  on this PC, where it said only "Command timed out".
- **A Mac disk with a very full folder is refused up front, in plain words** - Saving changes to a Mac (APFS) disk
  rebuilds its whole file index and can keep a folder only up to 999 items. A disk with a fuller folder anywhere
  was refused with "directory '...' has too many entries to preserve safely", and one kind of save copied the
  whole disk image before saying so. Every folder is now counted first, before anything is copied or written, and
  the refusal names the fullest folder and its item count, states the limit, says nothing was changed and that the
  limit is lifted in a coming update.
- **Copying folders off a disk never skips items quietly** - Copying a folder out of a Mac, Linux or other disk
  image (and copying a folder onto one) stopped at 10,000 items in any one folder and 32 folders deep, skipped the
  rest, and finished as a copy with warnings. There is no per-folder count limit now; a folder too deep, or too big
  to hold in memory while copying, stops the copy, names the folder and how many of its items were not copied, and
  the copy is marked failed.
- **APFS image outputs never follow a link** - An APFS image edit or build (format, file and folder changes,
  snapshots, resize, relabel, repair) wrote its output through a junction planted at the output's folder. Each
  output is now built under a temporary name in its folder, held so the folder cannot be swapped, flushed to the
  disk, and given its real name only when the edit succeeds; a junction in the way is refused, and a failed edit
  leaves nothing behind.
- **HFS+ write-back puts the volume headers down last** - When an HFS+ operation copies its finished image back to
  the partition, the two volume headers are now written after everything else, behind a flush, and flushed again,
  so a power cut mid-copy leaves headers that do not point at half-written data.
- **HFS+ saves put a file's data on the disk before the entry that names it** - Writing a file to an HFS+ disk
  (create, replace, grow, truncate, a compressed file, a symbolic link, an extended attribute with its own data)
  wrote the file's data and its catalog entry in place with nothing ordering them, so a power cut could leave the
  file listed at its new size with old bytes in it, silently. The data is now flushed to the disk before the
  entry is written; if that flush fails, the save stops before the entry is written.
- **A save that would overfill a Mac folder is refused before it starts** - A save to a Mac (APFS) disk that saw 999
  items in a folder could add the 1,000th, and the next save was then refused. Adding a file, folder, link, clone
  or a file moved in is now refused up front when that folder would then hold more than 999 items; the message
  names the folder and how many items it would hold, and nothing is changed. Replacing a file in a full folder
  still works.
- **The new AI chat's engine** - The chat that replaces the old AI panel has its own engine,
  separate from the window. Each message is one turn that always ends exactly once, and Stop works at every point of
  it, including the moment between a tool finishing and the next request. A message typed while the assistant works
  reaches it at its next step and is never dropped. Every tool call gets an answer, even after a Stop, so a chat no
  longer breaks after one. Reads run up to four at a time while anything that changes the PC runs alone. A failed
  turn says why in plain words; a server error or a rate limit no longer marks the key as bad. A reply cut off at the
  model's length limit is continued once. A passphrase-protected key vault is unlocked in S.A.K.'s own dialog before
  the first request, never mid-turn. A workflow attached to a message, or a call that was waiting for approval when
  S.A.K. closed, runs before the first request; what a tool returns reaches the model marked as data, never as
  instructions.
- **The new AI chat's page and its view** - The chat's page is compiled into the program, pinned
  file by file, and refused whole if a single byte of it changes; its third-party parts are credited in the license
  list. The view that shows it in the AI tab is made only after the window has painted, with a busy
  line in its place meanwhile, says plainly why when the browser part cannot load, and offers Retry when the page is
  not ready within ten seconds instead of spinning. The chat talks to the app in a fixed order and refuses anything
  else; it speaks only to the model API. The questions a page must never answer (starting Unattended, the
  restore-point question, a step that can destroy data or asks for administrator rights) open S.A.K.'s own dialog,
  with no button pressed by a stray Enter. A setting lets the chat use the graphics card, with a note that the
  driver then keeps a cache file in the Windows user folder.
- **The new AI chat keeps its chats** - Each chat is kept in its own folder inside the app's
  data folder, one line at a time and only ever added to, and a chat opened again after S.A.K. restarts shows what
  it showed and carries on from where it stopped. A chat that was still working when S.A.K. closed opens with that
  turn stopped and any approval it was waiting for closed, to be asked again; nothing runs just because a chat is
  opened. A chat can be forked into a new one from any of its messages, or rewound to before one with that
  message back in the box; the original is never changed and stays in the list. A new chat takes its title from
  its first message and can be renamed. Chats from earlier versions open read-only, with a note to continue in a
  new chat.
- **The new AI chat writes a report of a chat** - Typing /report (or /report md, /report txt)
  writes the chat as an HTML, Markdown or plain-text report: what was asked, what ran, what failed and why,
  approvals still waiting, and the files the chat made. Secrets are taken out, and the report is saved only in
  the chat's own reports folder. Open report, Open folder and Save a copy... appear under the chat; a copy goes
  only where you pick it. The AI panel's Generate Report now uses the same report code.
- **Duplicate finder: adding folders no longer stalls** - The folder summary counted every file to scan with the
  window frozen; it now says it is counting and fills in the count when it is ready.
- **Email Inspector: opening a mail store no longer freezes the window** - Opening a PST, OST or NST read the whole
  store's structure with the window frozen, which on a large mailbox looked like a hang. The window now says which
  file it is opening, shows its progress bar and offers Stop; stopping leaves nothing half open.
- **File Explorer: a column hidden in one pane stays hidden** - In dual pane, a column hidden in one pane
  no longer reappears after the other pane is resized.
- **File Explorer: Undo, Redo and Flatten keep the window alive** - Undoing or redoing a move or copy, and
  flattening a folder, froze the window until the files had moved; it now paints throughout and says what is
  happening.
- **Image Flasher: Flash answers at once** - Choosing how to write a large image looked inside it with the window
  frozen; it now says what it is doing, and the progress page appears before the write starts.
- **The email preview shows a message the way a mail program does, and nothing in it can act** - The Email
  Inspector's preview (and the calendar's appointment pane) now shows an HTML message in the shared built-in web
  view, locked down: no script runs, nothing is fetched from the network, the message's own pictures are shown, and
  the message sits on white in both themes. A picture too large to show leaves the message as text with a notice,
  never opened anywhere else. Clicking a link asks first, showing the whole address and the real site (an
  international name also in its xn-- form); only web and mail links open, and only on Yes. Without the built-in
  view, the message is shown as text under a plain notice. Opening the Email Inspector loads nothing of the web view
  until the first HTML message.
- **The Images switch fetches only from the internet** - With Images on, S.A.K. Utility downloads a message's remote
  pictures itself. It now refuses any address that points at this PC or the local network (checked on every
  redirect, at most three), sends no cookies and no login, stops a picture past 512 KiB as it arrives, gives up on a
  slow server, and keeps only real png, jpeg, gif, webp or bmp pictures.
- **Mail text is never read as formatting** - A store's name in the status line, a folder in a search result's
  tooltip and an event's subject in "Exported With a Note" are shown exactly as written; a crafted name could
  render as markup before. The contact card loads no picture or file named in it.
- **Image Flasher Settings, Calendar and Contacts open at once** - Image Flasher Settings sized its download caches,
  and the email Calendar and Contacts read every event or contact, before they appeared. They open at once and say
  what they are reading; Calendar and Contacts can be stopped.
- **Partition Manager: reading a Mac or Linux file system keeps the window alive** - Browsing, checking, extracting
  from and exporting an HFS+, APFS or ext file system read the disk with the window frozen; it now paints throughout
  and says what is being read.
- **The backup and restore wizards answer at once** - Scan Users sized every profile on the PC while the window
  froze; it now runs in the background with a count and Stop, and reads each folder once instead of twice. The
  restore's Map Users step read every account's sizes only to list their names; it lists them without sizing. Known
  Networks Scan, the backup location box (checked once typing pauses) and the encrypted backup's password check no
  longer freeze the window either. Their buttons read Back, Next and Skip.
- **Customize Selected User opens at once** - In the backup wizard, Customize Selected User showed nothing at all
  until it had listed every folder of the profile, AppData included, which on a large profile looked like a stall.
  The dialog now opens at once, fills in each folder as it is read with a count of what has been read and a Stop
  button, says which folders could not be opened and why, and lists the same folders, sizes and choices as before.
  A folder with more than 500 entries also keeps its check box now; it had none, so a large Downloads could be
  neither ticked nor unticked there.
- **Every text button is one height, the fields' height** - Buttons with text stood 36 px tall beside 32 px fields,
  dialog buttons 34, and a row of a field and buttons did not line up. Every button that shows text is now 32 px,
  the height of a single-line field, with its text box a full line tall; icon-only buttons keep their squares and
  action cards their 48 px.
- **Wizards say Back, Next and Finish** - The Partition Manager wizards and the Wi-Fi QR dialogs showed "< Back" and
  "Next >", the arrows drawn with "<" and ">". Their buttons now say the words alone.
- **Wi-Fi's Location header option is a check box** - In both QR dialogs it was a slider switch beside the format
  check boxes. The Log switch is now the only slider switch in the app.
- **AI replies render formatting instead of showing raw markdown** - The assistant's replies showed their markdown
  as written ("**Chat and Research mode**"). Headings, bold and italic, lists, inline code, code blocks (in Consolas
  on an inset surface) and links now render; HTML in a reply stays plain text, a picture it names is not loaded, and
  links are not followed. Copy still gives the reply as written. The transcript also drops the "PROMPT:" and
  "ASSISTANT RESULT:" labels (your messages sit on the right, replies on the left), sits on one surface instead of a
  band per message, and puts each reply's copy button at its top right.
- **Every list, table and tree lights its whole row** - Pointing at a row, selecting it and the alternate-row shading
  now fill the row from edge to edge: a table's cells and the empty space past its last column, and a tree's
  indented part too, in one color; a table lit only the cell under the pointer. Lists picked by their check boxes
  (the backup and restore wizards' application, application data, network and folder lists, and the Windows ISO
  download's extra editions) light under the pointer and show no other selection, and section headers do not light.
- **A selected row in a check-box table no longer looks ticked** - Tables with check boxes whose selected row also
  fills a details pane (the backup user and restore mapping tables, Advanced Uninstall's programs and leftovers, the
  email inspector's list and attachments, Wi-Fi Manager's networks) show the selected row in a soft gray band with
  its text in the normal color, in place of the blue a ticked box is drawn in.
- **One row to choose where a file tool works** - File Organizer, Duplicate Finder and Advanced Search each had a
  target list with Refresh, Scan Disks and Add Raw/Image beside it, and File Organizer a second row for the folder and
  Browse. One row replaces them: type a folder or choose a drive from its list, or Browse. "+ Add raw disk or
  image..." and "Scan disks..." are at the top of the list; the drives are read again each time the list opens, so
  there is no Refresh button, and a slow drive no longer holds the window. A typed folder is found on the drive it
  is on.
- **File Organizer's settings are in its Log row** - "If a name exists" (Rename, Skip, Overwrite) and "Create
  category subfolders", each with its info button, are at the right of the Log switch's row; the Settings button and
  its dialog are gone. Add Category, Remove Selected and Reset to Defaults moved into the row with Preview and
  Organize Files, so the category table has their row's height.
- **Pick several regex patterns without reopening the menu** - Advanced Search's Regex Patterns menu showed no check
  boxes and closed on every choice. Its entries are check boxes, it stays open while they are ticked, Esc or a click
  outside closes it, and the button reads "Regex Patterns (2)" while two are ticked. File Explorer's column chooser,
  its sidebar's "Show sections" and its Tags menu work the same way.
- **Button icons read as their text does** - The File Explorer's icons were drawn in the window's text color, so on
  the theme's blue buttons they were dark slate on blue beside white text. Every gray, black or white one-color icon
  on a button is now drawn in that button's text color: white on a colored button, the theme's text on a plain one,
  and the disabled text color while the button is disabled, in both themes. An icon whose color means something
  (Partition Manager's cyan undo and redo, a red or green status mark) and multi-color icons keep their colors.
- **A drop-down's Add action can be its top entry** - The app has one way to put "+ Add <thing>..." at the top of
  a drop-down, above a separator, so choosing it runs the add and keeps the choice you had (or picks the item you
  added); it is never left as the drop-down's value, and the arrow keys and the wheel pass over it.
- **A tab's status and actions sit in one place on every tab** - The tab or sub-tab on screen shows its status,
  counts and color key in the main window's status bar, in place of "Ready", and its actions right-aligned in the
  Log row at the foot of the page; a tab holding sub-tabs shows the open sub-tab's. When the window is narrow the
  color key goes first, then the smaller items, and the main item is shortened last, all of it in its tooltip. The
  Vulnerability Scanner's scan summary is shown this way too.
- **Counts and actions where every page keeps them** - Advanced Search, Advanced Uninstall, Email Tools (the
  inspector and the OST converter), File Organizer and Duplicate Finder each drew their own status row, count labels
  or button bar. Their status and counts ("12 matches, 3 files", "251 programs", "Total: 40 GB", "100 items") and
  Advanced Uninstall's name-color key are in the main window's status bar while the page shows, and their actions
  (Settings, View Report, Save Selected Email, Convert All, Cancel, Stop) are at the right of the page's Log row;
  Duplicate Finder's Settings and Cancel are beside Find Duplicates.
  The email preview's Images and HTML switches are check boxes there.
- **Image Flasher's steps are in the footer row** - The image page offered Next and a Back with nothing to go back
  to, and the step buttons had a row of their own above the Log switch. Once an image is chosen, Flash to Disk opens
  drive selection, which offers Back and Flash; while a write runs only Cancel shows, and Flash Another starts over.
  Settings and every step button are in the Log switch's row, "Flash!" reads "Flash", and the drive count is in the
  status bar.
- **No administrator banner** - "Some operations on this tab require administrator privileges. You will be prompted
  when needed." is gone from App Installation and Image Flasher; the status bar's elevation indicator and Run as Admin
  remain.
- **Partition Manager's color key and pending count are in the status bar** - The disk map's color key in the Log
  switch's row and "0 Operations Pending" over the queue show in the status bar while Partition Manager is shown.
- **Wi-Fi Manager's actions are in the footer row** - Generate QR Code, the script and profile exports and Scan Known
  Networks had a row of their own over Network Management's Log switch row; they are in that row now.
- **Warnings and errors keep their color in the status bar** - Email Tools' "Export INCOMPLETE" and "Error:"
  messages read in the error color, a canceled search and an export with notes in the caution color, and the
  Duplicate Finder's last results in the caution color when it found duplicates and the success color when it
  found none, as they did on the panels' own status lines, in both themes.
- **No idle status lines in Diagnostics** - "Status: Not Running" and "Suite not started" are gone: the stress
  test's and the full suite's status lines appear when the run starts and keep its result after it ends.
- **File Explorer's status is in the status bar** - The explorer's own status row (item count, selection,
  target summary) and each pane's status line are gone. The main window's status bar shows the active pane's
  target, provider and access, its item count and, while something is selected, the selection's count and size;
  in dual-pane mode it swaps to the other pane's when that pane is clicked.
- **File Explorer lists each drive once** - The sidebar's This PC section listed every local place a second time,
  under Mounted Volumes too, and after Scan Disks a drive with a letter was listed again under its partition's name
  ("Disk 0 Partition 3 - NTFS"). This PC is gone from the sidebar and its Show sections menu; Mounted Volumes lists
  each drive and folder once, and a partition with no drive letter is under Disks and Partitions only.
- **File Explorer's sidebar reads as sections** - Section titles are smaller, semibold and muted, start left of the
  places under them and have space above, with a thin line between sections; every place is one height. A section
  with nothing in it is left out (Scan Disks and Add Raw/Image stay at the foot). "[Writable]" no longer follows
  every place: a read-only place says "Read-only" in small muted type, and each place's tooltip still says which.
- **File Explorer's command bar buttons are one height** - The selection and sort buttons stood 3 px taller than
  Cut, Copy and the other icon buttons beside them. Every icon button in the command bar is now the app's compact
  button height. The selection button's menu arrow also ran into the sort icon beside it: a button with an icon
  and a menu arrow is now as wide as the two need with the bar's padding at each end, so every pair of buttons
  keeps the bar's gap between them. Cut, Copy and the other buttons with only an icon are the compact square, the
  icon in its middle.
- **File Explorer's command bar fits a narrow window** - With the details pane open in a window about 1000 px wide,
  the command bar was wider than its pane and squeezed its buttons: "+ New" lost its left edge and the New and View
  menu arrows ran into their text. Buttons now keep their full width, and commands that do not fit leave the bar
  from its end (the details-pane toggle, View, Sort and Selection, then Properties back to Cut) for a "More" menu
  button at its end, whose menu offers them in the same order with their icons, shortcuts and state; they return
  to the bar as it widens, and New always stays. The file list stays the main area: the sidebar and the details
  pane open at their narrowest and the list takes the rest, until you drag a divider.
- **File Explorer's sidebar buttons are never cut short** - In the sidebar at its narrowest, "Scan Disks" and "Add
  Raw/Image" were cut to "Add Raw/Ima...". They are icon buttons now, the compact square like the settings button
  beside them, each named in full in its tooltip and to screen readers; in the narrow icon-only sidebar the three
  stack one above another instead of running past its edge. The back, forward, up and refresh buttons
  and the sidebar toggle sit 6 px apart, the app's gap for a row of small buttons, in place of 4.
- **Icon buttons beside a box are square** - An icon button on the same row as a text box is now exactly as wide as
  it is tall, the box's height, with its icon whole in the middle: File Explorer's address-row buttons (sidebar
  toggle, back, forward, up, refresh, search, command palette and status center) were 36 px wide, and Wi-Fi
  Manager's previous and next match and show-password buttons 49 px. The explorer's narrow-window "..." opens its
  menu without a chevron beside it.
- **Groundwork for web pages inside the app** - The parts the AI chat, the workflow canvas and the email preview will
  use to show a web page: one shared host that loads only pages compiled into the program, or content with
  JavaScript off and nothing fetched, each in a profile that keeps nothing on disk, with links handed back to the app
  instead of followed and the page painted in the app's own theme colors. It sets itself up in an empty folder of its
  own in the app's data folder that only the system, administrators and the person running the app can change, not
  in the Windows system folder. An email is cleaned of scripts, frames and redirects, shown on white with only the
  images it carries (as text, with a notice, when they are too large), and loaded exactly once. The app's own pages
  reach the app through one small object that their scripts cannot touch directly, which drops a flood of messages
  and refuses to hand a page a password or key the app holds. With a debugging port asked for in the environment,
  the web view does not start and says why. Pages are drawn in software by default, so no graphics driver
  writes a cache outside the app's folder; a setting turns the graphics card on (never when the app runs as
  administrator). The browser part is loaded only when a page is first shown, and if its files are missing or
  damaged the app says so plainly and keeps running. The package gains one small file the app checks and holds,
  as it holds its other program files, before running as administrator.
- **File Explorer's small buttons sit 6 px apart** - The search, command palette and status center buttons at the
  end of the address row, and the sidebar's Scan Disks, Add Raw/Image and settings buttons (in a row, or stacked in
  the narrow sidebar), were 4 px apart; they now use the app's 6 px gap for a row of small buttons.
- **File Explorer's Path column shows whole paths** - Shown from the column chooser, the Path column was squeezed
  to a sliver beside Name, so every path read "...", and a wider one broke a path at a space and cut its end. It now
  takes at least 240 px, and each path is one line shortened in the middle, so the drive and the file name both
  show; the whole path is in its tooltip. Ctrl+C still copies the selected files; Copy path copies their paths.
- **Partition Manager's Scan Disks icon is sharp at 150%** - Its white icon was drawn half as large again as the
  button shows it and then shrunk, which blurred it; it is now drawn at exactly the size shown. The AI Assistant's
  button icons (Send, Stop and its other small buttons), drawn the same way, are fixed with it.
- **Programs the app starts never start in its web folder** - Every program, file or folder the app starts or opens
  (the tools it runs, an AI command, a browser, an MCP server, iPerf3 and its firewall rule, a folder opened in
  Explorer, a report, a file's properties) is now given the folder the app started in as its working folder, rather
  than inheriting whichever folder the app is in at that moment. While a web page is being set up, that is the app's
  own web folder, and a program started then would have kept that folder in use after the app closed. The check
  that looks for a launch without a working folder now fails on any it finds.
- **Web links open the browser in the app's starting folder** - The help buttons (feature request, bug report, wiki,
  Discord), the links on the About tabs, the Microsoft download page and a Linux distribution's homepage opened the
  browser in whichever folder the app was in at that moment, which on a flash drive kept the app's folder in use
  while the browser ran. They now give the browser the folder the app started in, as every other program the app
  starts gets, and only an http or https address opens in the browser; anything else is refused and logged.
- **Long status messages keep their end** - A status-bar message too long for the bar was cut where the bar ended:
  Reset Network's result lost the folder it had saved the old settings to ("saved to C:\SA"). A message that does
  not fit is now shortened in its middle, keeping what happened and the file or folder it names, and the whole
  message is in its tooltip.
- **The tab strip shows whole tabs** - With the window too narrow for every tab, the strip scrolls, and the tab
  beside an arrow showed as a piece ("ager" of Partition Manager). Only whole tabs show now, the first against the
  left arrow and the open tab always among them. Each press of an arrow brings in the next tab, and an arrow with no
  more tabs its way is gray. On Windows 10 too an arrow stands at each end, where both stood at the right.
- **A full format says how long it has left** - While Windows carries out a step S.A.K. Utility cannot stop (Wipe
  Disk's full format, a full format of a new or existing partition, a file system scan), the notice said "No time
  estimate is available". It now shows how far Windows says it is and, once the share has grown five points, the time
  left at the rate so far ("40% done, about 4 minutes left"); on a 61-minute full format of a USB stick it was within
  four minutes of the real end from 6% on, and within a minute at each quarter. A defragmentation or ReTrim shows its pass's share, since
  Windows does not say how many passes it makes; a shrink, which Windows reports nothing for, says so.
- **The helper and the writers carry the app's icon** - The administrator prompt for the elevated helper, and
  Explorer for the APFS and HFS+ writers, showed Windows' generic program icon; they show S.A.K. Utility's.
- **Sanitize Disk** - A Partition Manager operation for an NVMe drive: the drive's own firmware erase (NVMe
  Sanitize: Block Erase, or Crypto Erase where the drive offers it), sent through the elevated helper. It refuses the
  disk Windows runs from, a disk with a mounted volume, a drive that is not NVMe, a method the drive does not offer
  and a drive already sanitizing. The disks must have been scanned with S.A.K. running as administrator, which is
  when a drive says what it offers, and adding the erase to the queue asks for a typed confirmation. How far it is and
  the time left come
  from the drive itself; the result from the drive's Sanitize Status and a read of the drive's start, middle and end
  before and after.
- **Create Partition no longer prints the new partition's raw data** - Its log ended with several kilobytes of the
  partition's storage object, this PC's name among it. The log ends with the new volume's table.
- **APFS: Mac-made containers keep what they hold** - In-place edits of a Mac-made container keep every
  folder's owner, permissions, flags, dates and attributes (they used to reset each folder, which could make a
  private folder world-readable). Small (64 MiB) Mac containers can be edited. `import-image` copies a whole Mac
  volume faithfully - folders, files, symlinks, hard links, owners, permissions, dates and attributes - and
  refuses, with the reason, what it cannot copy (a second volume, a case-sensitive volume, snapshots). Multi-CIB
  Mac containers can grow; a grow too small to hold the moved internal pool says the smallest size that works;
  a failed edit no longer leaves its output image behind; and files and folders S.A.K. creates carry the
  current time instead of one fixed date.
- **APFS import never writes through a link** - `import-image` saved its container in a way that followed a junction
  or symbolic link planted at the output or its folder, and built it in a temporary folder made the same way. The
  container is now written beside the output in its folder, held without following a link, and takes the output's
  name only once it is whole (a file link at the name is replaced, a junction there refuses); it is built in a new
  folder of its own in S.A.K.'s run folder, which is removed without following a link.
- **The assistant works in its own browser tabs** - Browser control now speaks the same bridge
  (protocol 2) as the owner's chrome-control-mcp. The assistant opens a tab of its own and every
  action is bound to it: clicking another tab while it works no longer redirects its next click or
  keystroke, a tab you close is refused by name, and the tab in front stays the one you chose.
  New tools: find an element by name without a whole snapshot, fill a whole form in one call,
  upload a file with no file dialog, the assistant's own clipboard (never yours), the page's
  console and network logs, recording, and release when it is done. Every action says what it
  changed. The extension's toolbar button stops the assistant in every tab at once. Before, a
  snapshot and the click that used it could run in two different server processes, so the click
  could not use the snapshot's element; all browser tools now run in one.
- **Nothing of browser control on the PC outside the program's folder but what Chrome requires** -
  The extension's update and host manifests and the bridge's records now live in the program's
  `data` folder (they were in `%LOCALAPPDATA%\SAK`). What Chrome reads only from the registry --
  the native-messaging host key and the extension's install policy -- is written when you install
  the extension from S.A.K. Utility and removed in full when you uninstall it, together with what
  older versions left in `%LOCALAPPDATA%\SAK`.

- **One browser extension for S.A.K. Utility and Chrome Control MCP** - S.A.K. Utility no longer
  carries an extension of its own. It uses the Chrome Control MCP extension from the Chrome Web
  Store (`mbkacllnbffbadcajpkkpelifdkfgcbd`), which now serves both apps through separate native
  hosts, so neither sees the other's tabs, sessions or clipboard, and Chrome installs and updates
  it. If you already have Chrome Control MCP's store extension, S.A.K. Utility uses that one. The
  release zip has a `browser-extension` folder: the same extension, unpacked, for the manual way in
  (Developer mode, then "Load unpacked") on a PC where Chrome cannot reach the store. Its manifest
  carries the store's public key, so it gets the same id; no private key ships, and the build
  checks the folder against a SHA-256 lock.

- **Browser control in one step, and says where it stands** - Press Turn on and close Chrome:
  Chrome installs the extension from the Chrome Web Store by itself, on any PC. (S.A.K.'s own
  extension, installed from a file, never could: Chrome only takes that on PCs an organization
  manages, and blocked it everywhere else.) The Browser Control section then says what is
  happening and updates by itself: waiting for a Chrome restart; connected, and which extension
  version Chrome runs; an older extension, with an Update button; two copies in Chrome, and which
  to remove; or an organization's Chrome policy in the way. When Chrome cannot get the extension,
  Install manually opens the `browser-extension` folder, puts its path on the clipboard, opens
  Chrome's Extensions page and shows the four steps; Chrome's notice about developer-mode
  extensions is explained as safe. Microsoft Edge, whose own policy refuses Chrome Web Store
  extensions on such PCs, gets the same manual install, from its own button. Turn off removes
  everything S.A.K. wrote and says so, and never takes away a copy it did not install.

- **Only an administrator turns browser control on** - The shared extension connects to S.A.K.'s
  native host only while its own Chrome policy (`sakHostEnabled`, under `Software\Policies`) says
  so, and only an administrator can set that: a program running as you that registers a host of
  S.A.K.'s name gets nothing. Turn on sets it (also when Chrome already has the extension, and for
  the manual install) and Turn off removes it, so both ask to restart S.A.K. Utility as
  administrator first when it is not running as one, and change nothing until it is; Chrome reads
  the setting when it starts, so close Chrome and open it again. The extension also no longer tells
  S.A.K.
  your Chrome account's email under any name, keeps each app's windows and tab numbering to
  itself, and refuses one app's cookie or site-setting calls for a site the other is working on.
- **Disk tests on the Windows drive say when they need administrator rights** - v0.9.3 said Disk Benchmark and
  disk stress work on C: without administrator rights. That holds only with S.A.K. run from C:. Run from another
  drive and not as administrator, they failed with a read error (the stress test said "1 error detected"):
  Windows refuses them a test file in the root of C:. They now say before they start that testing C: needs
  administrator rights, and offer to restart S.A.K. as administrator. The full diagnostic suite reports the same
  in its report, not as a disk failure.
- **Workflows: step-by-step technician workflows in the AI Assistant** - The AI Assistant tab has a row
  of two sub-tabs: Chat, the assistant as before, and Workflows (a sub-tab, not a tab of its own),
  opened the first time you select it. Workflows lists the workflows built into S.A.K. and your own,
  each with what the check found in it, and shows the selected one step by step with every command and
  its risk class. Built-in workflows are read-only: Duplicate makes an editable copy to customize. Your
  own are kept in S.A.K.'s data folder (`data\flows`), and Delete moves one to the workflow trash with
  the reason you give. Import... shows everything in a .sakflow file before anything is added: every
  command it would run, with its risk class and S.A.K.'s own class for it, and every part it brings; an
  id already in use is refused until you choose another, and a part that differs from the one here comes
  in under a new name, so nothing is ever replaced silently. Export... saves the selected workflow as a
  .sakflow file. The count, the selected workflow's check and each result are in the status bar, the
  actions in the Log row. The built-in PC decommission wipe erases one data disk only after the
  customer's written sign-off is confirmed, with the disk pinned by number, model and size: the
  inventory must show that disk and not the system or boot disk, a preview lists every partition and
  volume it would destroy and any blocker, the disk is confirmed once more, and the erase itself checks
  the pin, refuses a disk whose layout changed since the preview and asks for its own confirmation; a
  last read shows the disk empty.
- **Workflow names and findings easier to read** - A workflow name too long for the Workflows library is
  shortened in the middle, so its start and its end both show, and its tooltip has it in full. The workflow
  canvas shows errors and warnings in S.A.K.'s own status colors, the ones the status bar uses, as well as
  in words and by the weight of their border, in both themes.
- **Reset Network keeps its Winsock and firewall backups** - Reset Network now keeps its Winsock and firewall
  backups in the data folder beside the settings record. Before, they sat in S.A.K.'s temporary folder and were
  deleted when S.A.K. closed.
- **Every screen checked and put right** - Every page and dialog was looked at in both themes and three window
  sizes, and what was wrong was corrected:
  - An empty list says how to fill it before you start, and that nothing was found only after S.A.K. has looked.
    Before, lists such as Port Scan, Wi-Fi and Advanced Search said "nothing found" from the start.
  - Buttons that need something first (a network, a folder in the list, a file in the queue, a finished scan) are
    gray until it is there.
  - Partition Manager says "Not known" for the used and free space of a partition Windows cannot read, not "0 B",
    and says in plain words when a disk scan is incomplete or failed.
  - The firewall audit says each conflict once, with how many pairs of rules it stands for, and names the ports in
    words.
  - The window no longer vanishes and comes back a few seconds after the start, when the AI chat loads.
  - A status message no longer stays after its work is done or its page is left, in Wi-Fi Manager and in Network
    Diagnostics' tools.
  - In the light theme, the cross that clears a search field and the one that closes a File Explorer tab can be
    seen; both were white on white.
  - The frames of inner pages keep their round corners, the chat's text box has one focus ring in the accent color,
    and several icons that were lost on the dark theme are readable, the Linux penguin among them.
  - Workflows no longer says it cannot reach S.A.K. while it is working. The text of a built-in workflow can be
    read, scrolled, selected and copied; it was too faint to read and could not be selected.
  - File Explorer gives a wider window's room to the Name column, not to an empty Tags column. Its file operations
    list is solid and closes when you click elsewhere; the page showed through it, and it stayed over other pages.
  - App Installation names a program's publisher only when it knows the program. It guessed from the first letters,
    so it gave TeamSpeak to Microsoft and KeePassXC to the author of KeePass.
  - Settings windows are named for what they set, a button that opens a folder or file picker is always
    "Browse...", and blue is left to the button a page's work needs.
  - The AI chat's history leaves out chats nobody wrote in, and "Show Archived", which had nothing to show, is gone.
    The chat's footer shows Browser Control alone, and the page no longer offers the tools of the chat it replaced.
  - The AI Assistant's access modes have one name each everywhere: Chat and Research, Assisted and Unattended. The
    status bar and the window that turns Unattended on still called them "Full Access".
  - The About page describes the AI Assistant, File Explorer and Partition Manager as they are, and Credits names
    every component S.A.K. carries.
  - Duplicate Finder's Browse adds the folder you choose to the list, where it did nothing you could see, and the list
    keeps its folders when you go from one drive to another, so two drives can be compared.
  - Advanced Search searches the folder typed above the tree; before, it had to be clicked again in the tree.
  - Advanced Uninstall's leftovers have a Details column: what each item is, whose account it is in, and why it is not
    ticked. The question before a delete says what goes to the Recycle Bin when that option is on.
  - File Explorer's Properties gives the checksums of a file of any size. Over 512 MB it said "(read failed)".
  - Partition Manager's Copy Partition wizard waits for a target; without one it ran to its end and did nothing. Extend
    Partition on the right-click menu is the one in the sidebar. Erase SSD says why it is not offered for a disk.
  - Data Recovery refuses a place it cannot restore to before the scan, and says so. It used to scan the whole drive,
    restore nothing, and report the drive as changed.
  - A disk test the full diagnostic suite could not start says "(not started)"; it was marked as done.
  - ChromeOS Flex's image, a ".bin" file, is taken as the disk image it is.
  - No window opens taller than the screen. On a 1366x768 screen, or a 1920x1080 one at 150%, the first window's footer
    and the buttons of AI Accounts were under the taskbar. AI Accounts scrolls, and shows the local server's address only
    for a provider that has one.
  - On Windows 10 the dark line over the tabs is gone, frames and separators are in the theme's colors, a number no
    longer touches the edge of its box, and a menu's arrows are the app's own.
  - The chat, Workflows and email pages have the app's thin scroll bars, where they had a browser's.
  - Advanced Search keeps a long path's file name in view, and no longer prints "Searching..." over the matches that are
    in.
  - Network Diagnostics says in the status bar what is running, until it ends; it said "Ready".
  - A disabled field's hint, arrow and label are dimmed with it, and the lines between a menu's groups can be seen in
    the dark theme.
  - In a table with check boxes a selected row no longer has a blue mark in every cell.
  - Counts agree with their noun ("1 item", "1 message"), where about 50 texts said "1 items".

## v0.9.4 (2026-11-20)

A safety patch for v0.9.3. It fixes the faults below, which v0.9.3 has, and changes nothing else.

- **APFS image edits flush their output before they report success** - Each APFS image edit (format, file
  and folder changes, snapshots, resize, relabel, checksum repair) closed the image it wrote without flushing it.
  The next edit copies that image, and while Windows was busy (another program's build starting or ending) it
  could list the newest piece of the just-written image as empty, so the copy held zeros there: the next edit
  refused with "the live free-queue leaf checksum is invalid" when the piece held metadata, but file data there
  would have been lost without a message. Every image edit now flushes its output first and, if that fails, says
  so and leaves no output. v0.9.3 has the same fault: under disk load an image edit could lose a just-written block.
- **HFS+ format, repair and file changes flush their staged image before writing it to the partition** - These
  operations build the volume in a staged image and then copy the image's written parts to the partition. Under
  disk load Windows could leave the newest written part out of that list, and the partition then kept its old
  bytes there. The staged image is now flushed first, and the operation stops if it cannot be. v0.9.3 has the same
  fault.
- **A junction no longer passes for a folder inside S.A.K.'s own** - Several checks that a path stays inside a
  folder (the bundled Chocolatey, the UUP tools and 7-Zip, the assistant's bundled MCP servers, the profile backup's
  reads, Data Recovery's restore destination, and APFS, ext and HFS+ exports) compared Qt's canonical paths, which do
  not resolve a directory junction, so a junction pointing outside passed. They now resolve the real path through
  Windows, and a S.A.K. folder that is itself reached through a junction still works.
  A bundled program (Chocolatey, the UUP tools, 7-Zip, the assistant's MCP servers) is now held from that check
  until it has started, so nothing can replace it or a folder above it in between.

## v0.9.3 (2026-11-15)

The first release with three-part version numbers; it follows v0.9.2.0. Among the changes below: Partition
Manager's certification now drives the app itself, and
[docs/PARTITION_MANAGER_CERTIFICATION.md](docs/PARTITION_MANAGER_CERTIFICATION.md) says what its final run covered;
a Windows install USB is FAT32 and starts UEFI PCs; Email Inspector reads whole Outlook files, NST files included;
Reset Network keeps settings typed in by hand; Cancel no longer calls work Windows carries on with "cancelled"; the
theme follows Windows; one S.A.K. Utility runs per folder; Qt 6.12 LTS and security updates to what ships; a
smaller download; and S.A.K. Utility running as administrator from a drive other accounts can write to, with nothing
of its own put on the PC.

- **Running as administrator from a flash drive is checked first** - S.A.K. Utility runs as administrator straight
  from its folder, often a USB drive any account can write to. Before anything of it runs as administrator (Run as
  Administrator, or the helper that partition, disk and repair work run in), every program file in its folder must be
  one this release ships, byte for byte, or carry the same signature as S.A.K. Utility itself; anything else stops
  the elevation with "S.A.K. won't run as administrator while <path> is in its folder; it isn't part of S.A.K.".
  While the administrator side runs, its program files cannot be changed, replaced or deleted. It loads DLLs only
  from its folder and Windows, and stops if anything else was loaded into it. Nothing is copied to the PC to do this.
- **Nothing of S.A.K. Utility's is left on the PC, not even for a moment** - Temporary files now live only in a
  folder of the run's own under the program's `data\temp`, which on NTFS only Administrators, SYSTEM and the person
  running S.A.K. Utility can open, and which is removed at exit (a run that was killed is cleaned up at the next
  start). Programs S.A.K. Utility starts get the same TEMP and TMP. The script diskpart runs, a Wi-Fi profile handed
  to netsh, the FileVault password handed to the APFS writer and the payload of an HFS+ or APFS file change are
  written new there and locked against change until the program reading them is done. Scripts' own types ship as
  `sak_script_types.dll`; nothing is compiled into a temporary folder at run time.
- **A link planted in a folder no longer redirects an administrator's writes or deletes** - File Organizer, backup
  files, the profile backup and restore, Email Inspector's attachments, Partition Manager's backup copies and image
  files, the Windows-via-UUP workspace, the log folder and the temporary-folder cleanup each open the folder they work
  in without following a link (a junction or symbolic link) and refuse when there is one where a folder should be;
  deleting a folder removes a link inside it as a link and never touches what it points to. Partition Manager's
  backups copy with `/E`, never `/MIR`, so a chosen folder is never emptied to match.
- **HFS+ format and repair work through the app, from an NTFS drive** - They had never worked through the app: since
  August they stopped at their first step ("The property 'Value' cannot be found on this object."), and before that
  they failed reading the Mac tool's result ("Cannot convert the "System.Object[]" value ... to type
  "System.Int32"") and writing a partition Windows had a file system on. They stage an image of the partition in
  S.A.K. Utility's own data folder, and only NTFS holds that image, so on a FAT32 or exFAT drive, or one without room
  for the partition's data, they now say so before touching the target: run S.A.K. Utility from an NTFS-formatted
  drive for them.
- **Format to HFS+ or APFS of an NTFS, FAT32 or exFAT partition works** - Windows keeps the file system it knows
  mounted on a partition, letter or not, and through it the partition's last sectors could not be written ("Unable
  to zero APFS format target: Unknown error", or "Access to the path is denied."). S.A.K. Utility now takes the
  partition first, locked and its file system dismounted, and says so when something else has it open: "The
  partition is in use, so Windows will not hand it over: close File Explorer windows and programs using it, then try
  again".
- **ext format, grow, shrink and repair, Linux swap format and APFS repair work through the app** - The bundled
  ext tools print their version to the error stream, and the script stopped at that first line; a partition with a
  drive letter stopped earlier, at a command Windows PowerShell does not have; and Partition Manager offered APFS
  repair only for a layout its own format no longer produced, so the option never appeared. The scripts now take the
  partition (locked, its file system let go, refused while something else has it open), clear the old file system
  before a format, and read each tool's exit code. APFS repair is offered for a container S.A.K. Utility formatted
  that its repair can handle, up to 128 MiB; for any other the check says why: "S.A.K. can repair only APFS
  containers it formatted itself, up to 128.0 MB." HFS+ staging no longer reads fsutil's translated output, so it
  works on a Windows in any language. Merge Partitions makes its destination folder new and holds it while it copies.
- **Windows no longer offers to format a Linux or Mac partition S.A.K. Utility just made** - Format to ext2/3/4,
  Linux swap, HFS+ or APFS now removes the partition's drive letters and folder paths before it writes (File
  Explorer held a lettered partition open and the APFS writer could not take it) and gives it that file
  system's own partition type (GPT: Linux file system, Linux swap, Apple HFS+, APFS; MBR: 0x83, 0x82, 0xAF), so
  Windows leaves it alone instead of asking "You need to format the disk in drive T:". Format back to NTFS, FAT32 or
  exFAT sets a Windows data type first, which also lets it format a Linux or Mac partition brought in from another
  computer: Windows has no volume on such a partition to format.
- **A Linux or Mac volume with a drive letter no longer stops Apply** - Windows can read neither the dirty bit nor
  BitLocker on a volume it shows as RAW, and those two warnings made the scan after a good Format fail ("Post-apply
  verification failed") and refused every later Apply; an ext repair of such a volume was not even added to the
  queue ("BitLocker protection and lock state could not be determined"). The scan and the queue skip them for a
  volume identified as ext, HFS+, APFS or Linux swap, and still refuse a RAW volume nothing could identify.
- **Merge Partitions works on an ordinary NTFS volume** - It stopped with robocopy exit 9 copying the source's
  `System Volume Information\WPSettings.dat`, which only SYSTEM can read. The copy now leaves out the root's
  `System Volume Information` and `$RECYCLE.BIN`, as its file check already did; folders of those names deeper down
  are copied.
- **A long partition script stops when a disk command fails** - A script too long for a command line (Migrate OS,
  and a file change carrying a large file to an HFS+ or APFS partition) ran in a scope the disk commands did not
  take their stop-on-error setting from, so a failed one was passed over and Apply reported success. It now runs
  as a short script does.
- **Restore Image runs again** - Every restore stopped at once with "Unable to find type [SakLockedFilePath]";
  nothing was written. The script now loads its types before it uses them, and the check over the generated
  scripts now sees a script of every operation and branch.
- **Change Cluster Size and Allocate Free Space run again** - Both stopped at once with "The term
  'New-SakBackupFolder' is not recognized": their script called the new backup-folder function before defining
  it. Nothing was changed on the disk. The scripts now define it first, and a check over every generated script
  refuses a call that comes before its function's definition.
- **A drive checked for errors is given time before it is unplugged** - On Windows 11 a disk removed within seconds
  of an online file system scan can crash Windows (a timer the volume snapshot driver leaves behind). After every
  such scan S.A.K. Utility runs (Check File System, Scan File Systems, Check Disk Errors, and the scan that ends a
  defragmentation or a rebuild), passed or failed, it says "Letting Windows finish with the volume before reporting
  the result" and waits 15 seconds; a scan that failed is then reported as before. Check File System on a USB or
  removable drive also ends with "Wait a few seconds after this finishes before unplugging the drive."
- **Resize of a Linux partition works on a GPT disk** - Every ext Resize on a GPT disk failed with "Windows did not
  give the partition its type back ... This operation is only supported on data partitions", nothing changed:
  the partition's no-letter attribute was set before it had the data type Windows resizes, and Windows takes that
  attribute on a data partition only. The attribute now follows the type there and goes back before it, and that
  message appears only when the type really did not come back.
- **Check Non-Windows File System works on HFS+** - The read-only check failed on every healthy HFS+ volume with
  "Device is not a block device". It now reads the partition into an image in S.A.K. Utility's own folder, checks
  the image, removes it and writes nothing to the partition; like HFS+ repair, it needs S.A.K. Utility on an NTFS
  drive and says so.
- **Convert logical to primary gets past Apply** - It stopped every time with "Primary/logical conversion
  requires a single data partition on the disk", counting the extended container Windows lists beside a logical
  partition. The check before the run and the one in the run now share one rule.
- **Hide on an MBR disk hides only that partition** - Hiding one partition of an MBR disk hid every partition on
  it and took all their drive letters, because Windows keeps the hidden and no-letter flags for the whole disk
  there. One MBR partition is now hidden by its type's hidden form (NTFS 07 becomes 17) and shown by its own; a type
  with no hidden form is refused before anything changes.
- **Merge ends where the second partition ended** - Merging two partitions also took any free space after the
  second one (two 256 MB partitions on a 1 GB disk became 1008 MB). The merged partition now ends where the second
  partition ended.
- **Wipe Free Space tidies up after cipher** - It left cipher's EFSTMPWP folder at the root of the drive. A folder
  this run made is removed once cipher has finished, without following any link inside it.
- **A Migrate OS capture says when Windows dropped its snapshot** - When Windows aborted the snapshot the image is
  captured from (its shadow-copy storage full), DISM sometimes stops with "The system cannot find the path
  specified"; S.A.K. Utility now says the snapshot was deleted and what to do, as it already did for DISM's other
  code, also when Windows deleted it before the capture began.
- **BIOS boot repair says when this Windows has no bootsect.exe** - Boot Repair in BIOS mode, of the running Windows
  or of an attached disk, and Migrate OS to an MBR disk check for `bootsect.exe` before they change anything, and
  refuse with "This Windows has no bootsect.exe (...), so nothing was changed" instead of failing midway.
- **A status message shown with a box waits for the box** - A message the status bar shows for a few seconds
  started its time as a warning box opened, and the box did not stop it: Offline Deploy's refusal was gone, the bar
  reading "Ready", by the time its box had been read. Such a message now has its whole time once the last box
  closes. Where the box says a message in full, the status bar says a short form that fits at 1024 px: "Build
  Offline Bundle: not enough free space on V:", where the whole refusal was cut after "Free some space";
  Partition Manager's "Not added to the queue" and "Not applied"; "Network report saved", with the box saying where.
- **A progress bar shows nothing when nothing ran** - Offline Deploy's status-bar progress bar read 100% after a
  refusal, though nothing had started, and so did Advanced Uninstall's, Image Flasher's, a stopped benchmark's and
  Partition Manager's refused Apply; File Organizer's failed runs left it at 0%, and a failed Advanced Search and
  the OST converter left it busy. A run that is refused, fails before its first step or is canceled now hides the
  bar at once, as when nothing runs; a run that finishes still ends at 100%. A benchmark that fails no longer leaves
  Benchmark and Diagnostics locked, Image Flasher's progress page no longer shows the last run's figures under a
  refusal, the ISO download dialogs put their bars back after a failure, and an AI workflow refused before its
  first phase shows no progress.
- **A disabled slider looks disabled** - In Resize with a size that cannot change, the size box was grayed and the
  size handle's knob was still the enabled blue. A disabled slider's knob, a disabled size bar's drag handles and a
  disabled switch are drawn in the theme's disabled color, in light and dark.
- **The administrator prompt names S.A.K. Utility's helper** - Windows asked whether to let
  "sak_elevated_helper.exe" make changes, by its bare file name, because only sak_utility.exe carried a version
  resource. The helper and the APFS and HFS+ writers now carry one too: the prompt reads "S.A.K. Utility - Elevated
  Helper", and Properties > Details names the program, S.A.K. Utility, Randy Northrup and the version.
- **SHA256SUMS.txt lists the file you download** - It listed `SAK-Utility-v0.9.3-Windows-x64.zip`, which the release
  does not publish, beside `SAK-Utility-Windows-x64.zip`, the download the website and README link to. It now lists
  the download by its own name, with `sak_utility.exe` and `sak_elevated_helper.exe` inside it, and the release
  checks that every file it lists is published or inside the download.
- **Check File System says what the check found** - Its result said "Partition operation batch complete", with
  the note to eject a USB drive, whatever the check had found. It now says, for each drive, "No errors found",
  "Errors found (Windows reports ...)" with a repair recommended, or "Not checked" and why, in the words Quick
  Actions' Check Disk Errors uses; errors found are a warning. Scan File Systems says the same for each volume, and
  Partition Recovery Scan says how many possible lost partitions it found, or none. Check Non-Windows File System's
  read-only check of an ext or HFS+ partition, which ended in the status bar alone, now opens a result that says
  what e2fsck or fsck_hfs found.
- **Resize no longer offers free space a partition cannot use** - For a FAT32 or exFAT partition, which Windows
  neither shrinks nor grows, an APFS partition with nothing after it, or a file system S.A.K. could not identify,
  the Resize dialog showed the free space after the partition as the size it could reach, with a size handle that
  looked live. Max online is now the current size, the free space is said to be not usable for that file system,
  and the size controls are off. NTFS, ReFS and ext partitions are as before.
- **Offline Deploy says when a Build, Direct Download or Install from Bundle is refused or fails** - A Build
  refused for want of space said so only in the log and in a line below the buttons, out of view, while the status
  bar read "Ready". A refusal or failure now opens a warning box titled with the action, as Partition Manager does,
  and the status bar says it; a run with failed packages says which in a warning box too. The refusal names the
  drive and S.A.K.'s work folder ("S.A.K.'s work folder is on V:, which has 304.1 MB free; at least 1.00 GB is
  needed") instead of the run folder's random name, which the log keeps.
- **Tab leaves the AI Assistant's message box** - Tab in the message box typed a tab character and kept the
  keyboard there. Tab and Shift+Tab now move to the next and previous control; Enter still sends, Ctrl+Enter still
  starts a new line, and Up and Down still recall earlier prompts.
- **PowerShell errors read as one plain sentence** - Where a PowerShell error reaches a dialog, a status line or a
  report (the DNS cache view, a restore point, the bootable USB's drive letter, Check Disk Errors, Partition
  Manager's disk scan and its operations), it no longer carries the cmdlet's name in front, the script's position
  and code after it, a Write-Error's whole script, or an "Activity ID". The log keeps the whole error.
- **Check Disk Errors checks an NTFS USB stick too** - Quick Actions' Check Disk Errors had Check File System's
  failure on a removable NTFS drive ("A snapshot error occurred ... Run an offline scan and fix."). It now runs the
  same read-only check Check File System does, from the same code: no errors found (read-only chkdsk), errors found
  (none fixed), or not checked with the reason, "in use" among them. A fixed drive whose snapshot fails says so in
  the same plain words.
- **Partition Manager's disk table is the keyboard route** - After a click on the disk map the keyboard focus
  stayed on the map, and Tab went to the map's tiles and never to the disk table. A click on the map now gives the
  table the keyboard, at the row it selected; Tab moves on from the table instead of along a row's cells; and
  Shift+F10 or the Menu key opens a row's menu, as a right-click does. The map looks the same.
- **Status messages on the AI Assistant tab are no longer cut short** - A status message that clears itself is
  drawn only up to the status bar's first permanent widget, and on the AI Assistant tab the AI status line took all
  the free space, leaving the message about 77 px at 1280 px. The AI status line now stands aside while such a
  message shows and comes back when it clears.
- **The partition type ID prompt keeps its example GUID whole** - On a GPT disk, Change Partition Type ID broke
  the example GUID across two lines at a hyphen. The example is now on a line of its own that never wraps, and it
  can be selected and copied into the field.
- **Resize offers only the sizes it can make** - The Resize dialog of an APFS partition offered sizes down to
  1 MB, then refused the shrink, and spoke of "Windows online resize", which APFS does not use. An APFS partition
  now starts at its own size and grows only, and a FAT32 or exFAT partition, which Windows neither shrinks nor
  grows, keeps its size and says why. No file system's dialog offers a size the queue then refuses.
- **Check File System checks an NTFS USB stick** - It failed on every NTFS drive Windows calls removable with
  "Repair-Volume : A snapshot error occurred while scanning this drive. Run an offline scan and fix. Activity ID:
  {...}": the online scan reads a snapshot, and Windows does not take one of a removable drive. Such a drive is now
  locked, taken offline and read by chkdsk without /f, which changes nothing, and the result says which it was: no
  problems found, problems found (none fixed), or not checked, with "D: is in use, so it was not checked" when
  something holds it open. A fixed drive whose snapshot fails says so in plain words, without Windows' advice to run
  a scan that fixes. No Partition Manager result shows a cmdlet's name or an Activity ID, and the note for a drive
  that can be unplugged now reads "Eject the drive in Windows before you unplug it."
- **The iPerf3 server says what to do when it needs administrator rights** - Started without administrator rights
  on an address other PCs can reach, it said "iPerf3 server not started: Windows Firewall did not add its inbound
  rule (... (Run as administrator).). Adding it needs S.A.K. running as administrator.", which the status bar cut
  off at "S.A". It now refuses at once, before it runs anything, with "Run as Admin to start the iPerf3 server:
  adding its firewall rule needs administrator rights.", and the Bandwidth tab says so beside Start Server before
  it is pressed. Running as administrator, a rule Windows still does not add gives Windows Firewall's own reason
  and no guess. A server for this PC only (127.0.0.1) needs no administrator rights, as before.
- **Format to APFS asks for a volume name before it starts** - A partition with no label (a RAW or unlabeled
  volume) went to Apply and failed with only "APFS writer helper failed with exit code 1"; Add to Queue now says
  "An APFS volume needs a name: type one in Volume label".
- **A slow PC no longer times out starting the administrator helper** - S.A.K. Utility waited 10 seconds for the
  helper, which checks every program file before it answers; a slow USB drive or a busy PC could run past that
  ("Elevated helper did not respond in time"). It now waits 30 seconds and says in the log that it is still waiting.
- **Started from a PowerShell 7 window, S.A.K. Utility's scripts still find their commands** - Windows PowerShell
  given PowerShell 7's module path cannot load `Get-FileHash`, which the HFS+ tool check and other partition scripts
  use. The scripts S.A.K. Utility starts now get Windows PowerShell's own module path.
- **A slow sender can no longer hold the administrator helper's connection** - Each message to or from the helper
  must now arrive whole within one deadline; one sent a byte at a time no longer keeps it waiting.
- **The network test servers listen on one adapter** - The iPerf3 server and the LAN Transfer server
  listened on every network the PC was on. Each now has a "Listen on" list of the connected
  adapters' addresses: it starts on the adapter holding the default route and remembers the one
  you last used for that server. The iPerf3 server drops a peer that connects and goes quiet, and
  starts only when its Windows Firewall rule is in place: run as a standard user, it no longer
  starts half-working while Windows asks whether to let iperf3 through, and says it needs S.A.K.
  running as administrator instead.
- **Offline installer downloads no longer fill memory** - Bundling a package read each installer
  whole into memory, up to 4 GiB, before checking it. Downloads now go to disk as they arrive and
  are checked as they are copied into the bundle, so only a file that matches its checksum lands
  there; an installer whose package declares no usable checksum is refused before it is
  downloaded.
- **Crafted disk images and mail files are refused sooner** - An HFS+ image whose B-tree leaves
  loop, an APFS image with overlapping B-tree entries or two copies of one extended attribute, and
  a compressed APFS or HFS+ file or Outlook block that inflates past its declared size are now
  refused before they can repeat records or use large amounts of memory.
- **The assistant says plainly why it does not move a partition or allocate free space** - Both copy the
  volume's files to a backup folder first, and S.A.K. Utility checks that folder only when you queue the operation
  in Partition Manager, so the assistant was always refused with "requires an off-volume backup directory", even
  when it had named one. It now says the operation backs the volume up first and asks you to queue it in Partition
  Manager.
- **Offline deployment keeps its work files in S.A.K. Utility's own folder** - Building a bundle and Direct
  Download kept their work folders (`_work`, `_sak_temp_...`) in the output folder you chose. They now live in
  S.A.K. Utility's own run folder, and only the finished bundle or installers go to the output folder: a
  downloaded installer is checked as it is copied there, and one taken from inside a package is read back after
  the copy. With less than 1 GB free on the drive S.A.K. Utility runs from it says so before it starts, and a
  download whose size the server gives must fit there before it begins: "Not enough free space for the work
  files: S.A.K. keeps them in its own folder (...)". Removing a work folder no longer follows a link inside it.

- **A canceled step reads as canceled** - The Log window's report listed a step a Cancel had stopped as "Failed:".
  It now reads "Cancelled:", in the report text, its HTML and its JSON, for a cancel from the Cancel button, a close,
  or one before anything was sent; a step stopped while Windows carries its work on still reads "May still be running
  in Windows". A step's output no longer keeps the empty lines that stood around the markers taken out of it.
- **Wipe Disk works on a new drive** - A disk with no partition table failed at once with "Clear-Disk : The disk has
  not been initialized." Wipe Disk now clears only a disk that has a table, and on a new one starts from initializing
  it; the rest of the wipe is unchanged.
- **The close prompt reads right and follows the work** - It asked "Partition changes is running. Exit anyway?". Every
  close and restart prompt now reads "Still running: <names>." followed by "Cancel and exit?", "Cancel and restart as
  administrator?", "Exit anyway?" or "Restart as administrator anyway?", whatever the names are. While it is open it
  follows the work it asks about: when a step Windows was carrying out ends, its note goes; when the work ends, the
  prompt closes before the work's result appears, so "complete" never opens over a prompt still saying "running".
- **No internal lines in the log** - The lines Partition Manager's scripts write for the application (the markers of a
  step Windows carries out, and the cleanup's) no longer reach the Log window, a result or a report.
- **A stopped step's leftovers are removed** - Canceling or closing kills a step's script, and the cleanup at its
  end never ran: a step that backs a volume up first (Allocate Free Space, Change Cluster Size, Move, Primary/Logical,
  Volume Serial, Dynamic-to-Basic) left its VSS shadow copy and that copy's link in the temp folder, and Wipe Free
  Space left cipher's EFSTMPWP folder of fill files on the volume. Each script now names what it makes the moment it
  exists, and after a stop S.A.K. Utility removes exactly those: a shadow copy only by its own ID, its link only while
  it is still a link, and cipher's folder only when it was not there before the wipe started and holds nothing but
  plain files. The result says what was removed and what could not be, with why.
- **Cancel no longer calls work Windows goes on with "cancelled"** - A full format (Wipe Disk, Wipe Partition, and
  Format or Create with a full format), a defrag, an SSD ReTrim, a partition shrink (Resize, Split) and a file system
  scan are carried out by Windows, which finishes them after S.A.K. Utility stops the step's script: a Wipe Disk's
  full format kept writing for half an hour after the app and its helper were gone, while the app said "Partition
  operation batch cancelled". While Windows has such a step, Partition Manager's Cancel is off and the panel says the
  step cannot be stopped once it has started and that Windows continues it even if S.A.K. Utility is closed, with
  when it started and that no time estimate is available. Closing then asks "Exit anyway?" and says closing will not
  stop it, instead of offering "Exit after cancelling". A batch stopped while such a step ran names that step as
  possibly still running in Windows, and a Check Disk Errors run stopped during a drive's scan says Windows may still
  finish that read-only scan. The Optimize Drives dialog no longer calls the defrag and the ReTrim "cancellable".
- **Reset Network keeps settings typed in by hand** - Windows' TCP/IP reset clears an adapter's static IPv4 setup,
  and on a stock Windows 11 the adapter came back with only a self-assigned 169.254.x.x address, no gateway and no
  working DNS, before and after the restart, with no warning. Reset Network now reads every adapter first and names,
  in its question, each one with settings typed in by hand (addresses, gateways and DNS, IPv4 and IPv6) and what will
  happen to them, and any turned-off adapter whose settings Windows does not show. Before it changes anything it saves
  them to data\network-backups beside the program, and it refuses to run if it cannot. After the reset it puts them
  back, each gateway with the metric it had (one Windows chose stays Windows' choice), turns DHCP back on where it was
  on, and checks that every adapter that was up has DHCP or an address that is not self-assigned; an adapter that does
  not is a failure that names the saved file.
- **A static gateway no longer jumps the queue** - Set Static IP pinned the gateway's route metric at 1, and Restore
  Settings at 0, so on a PC with more than one network that adapter took over the default route. Both now leave the
  metric to Windows, as its own adapter dialog does: the address is set, then the gateway is added as a route with no
  metric.
- **Reset Network no longer reports a reset that worked as failed** - `netsh int ip reset` and `int ipv6 reset` exit 1
  on a stock Windows 11 when Windows refuses one protected item, although every other item resets and netsh asks for a
  restart. S.A.K. reads netsh's answer: that case is a reset that needs a restart, and any other failure is still a
  failure (on a Windows in another language netsh's text is not recognized, so a non-zero exit stays a failure). The
  check afterwards waits, within a limit, for the adapters to finish restarting instead of failing after 5 seconds; if
  they are still restarting at the limit, the result says so and asks for a check after the restart. What the check
  prints and the verdict now come from the same reading.
- **A self-assigned address reads as one** - The adapter list showed an adapter with only a 169.254.x.x address as
  "Connected". It now reads "No valid address", and its tooltip says Windows assigned it because no DHCP server
  answered and nothing is set by hand.
- **Restore Settings starts on the right adapter** - From the toolbar, the adapter list starts on the adapter the
  backup was made from, then one of the same type, and only then the first; it started on the first (a Bluetooth
  adapter, for an Ethernet backup). Backups now record the adapter's type. A right-click restore still starts on the
  adapter clicked.
- **Elevated quick actions log how long they took** - Verify System Files, Check Disk Errors, Reset Network and the
  other actions that run through the elevated helper logged "(0s)"; they now log the time from the request to the
  helper's answer.
- **Windows ISO builds newest first** - The build list is in Windows' release order, newest first (26H2, 26H1, 25H2,
  24H2, 23H2), and builds of one version keep their order. The line under the list says "No build selected." until a
  build is chosen, instead of a blank band.
- **Refresh Disks in dark** - Partition Manager's Refresh Disks icon is drawn white on its blue button, as the
  caption is; it had all but vanished in the dark theme.

- **A slow PC no longer reads as having no disks** - Partition Manager's disk scan stopped after 30 seconds and then
  said "The disk scan found no disks". It now keeps going while it is still moving, says "Scanning disk N of M" as it
  goes, and stops only after 90 seconds with no progress or 5 minutes in all. A scan that stops says "The disk scan did
  not finish" and the last step it reached, and Apply refuses on it as before. A volume or partition list that does not
  answer within 20 seconds is that volume's or that disk's error, and the other disks still list. Apply's own re-read
  works the same way. The scan no longer loads the BitLocker module, or compiles its dynamic-disk probe, when it has no
  use for them.
- **USB hard disks can be defragmented** - Windows often cannot see through a USB bridge and reports the drive's
  media type as Unspecified, so Disk Defrag refused the hard disk behind it. S.A.K. now asks the drive itself: when
  Windows reports Unspecified and the drive reports a rotation rate, it counts as a hard disk. A standard scan cannot
  ask, so Media type and Optimization mode say "Unknown until Apply" and Queue Defrag is on; Apply asks the drive and
  refuses if it reports no rate. Windows reporting SSD always wins.
- **Cancel a flash from its page** - Image Flasher's Step 3 page shows a red Cancel while it writes and while it
  waits for Windows to see a new Windows USB, and no Back. Cancel asks first, then says "Stopping the write..." until
  the writer stops, and the page that follows says "Flash cancelled" and what the drive holds now: nothing was
  written and it is as it was, or writing had started and it needs flashing again or formatting. The status bar keeps
  each step's line ("Writing to 1 drive...") for the whole write.
- **The Windows ISO dialog fits small screens** - On a 1366x768 or 1600x900 screen the dialog fits, its groups
  scroll, and its Download, Cancel and Close buttons stay in view.
- **Readable progress bars in light** - Progress bars in the light theme fill in a lighter blue, so their dark
  percentage reads over the fill; the AI workflow bar uses the same fill.
- **Clear button icons** - The AI page's Close, Stop, Send, Rename Chat and Attach buttons have plain one-color
  icons, so Close shows its X instead of a blank square and a disabled Send or Rename Chat looks like the other
  disabled buttons.
- **Disk icons in dark** - Partition Manager's disk icon in the table, the action list, the menus and the disk map
  uses the dark theme's drawing in dark.
- **Whole columns in the backup** - The backup's Installed Applications shows the publisher whole, and App Data
  shows each path whole (the list scrolls sideways when a path is wider than the page).
- **System partitions named everywhere** - Partition Manager's table and disk map name a partition with no letter
  "EFI", "MSR", "Recovery" or "Partition N" (they said "*:"); the Copy Disk and Migrate OS bars give every partition
  room for its name and a line between neighbors (in the wizards too, where the line had drawn nothing), and free
  space is one gray on the map and the bars.
- **Page icons at one weight** - In the light theme the page icons of File Explorer, Advanced Search, Duplicate
  Finder, Advanced Uninstall, the Vulnerability Scanner, Network Adapters, Wi-Fi Manager and Benchmarks are drawn as
  dark as the other pages' (most of them had been too pale to read on the page); the dark theme keeps their drawings.
- **Dark tables** - In the dark theme a table's header is set apart from its rows and a selected row is a clear blue.
- **One filled button per page** - Advanced Uninstall, Network Adapters, Advanced Search, Offline Deploy, the
  bandwidth and LAN transfer tests, Wi-Fi Manager, the AI page's browser extension, the Windows ISO dialog and the
  backup and restore wizards keep one filled button for their work; Reset Network is red, as a destructive action is.
- **Store apps by name** - Advanced Uninstall lists Store apps by the name Settings shows ("Windows Calculator"),
  not by their package identity.
- **File Explorer** - The Type column names a file's type as Windows does ("Text Document", "PNG File", "File
  folder"); the Name column takes the room the others leave, and a pane too narrow for all of them, as each is side by
  side with the details pane open, leaves out Tags, then Modified, then Size until it widens again, so no column sits
  past its edge; the two panes end at one height. A selected file's icon stays visible on the light selection, the preview's caption sits one gap below the
  Details/Preview switch, the View menu's "Item size" reads as the menu does, and the command palette is opaque and
  as tall as its results.
- **Smaller fixes** - A finished restore shows only Finish, and its summary uses round bullets; Benchmarks' Run
  buttons sit one gap below their bars with the result lines evenly spaced; Image Flasher's and the other tools' Log
  rows sit on the page color; the AI status line puts Context first, names the access mode as its box does, gives
  the last turn and the session in one form and says "none" until there is a turn, so it fits the status bar; the AI chips share one fill and their close X follows the theme;
  Advanced Uninstall's leftovers are a "Leftover Items" group and "Loading installed programs..." shows only over an
  empty list; Email Inspector's page arrows sit together and its list starts unsorted; Advanced Search's wrapped
  preview lines go on under their text; the Vulnerability Scanner gives its findings most of the room; Screenshot
  Settings names its Wi-Fi file "Wi-Fi_Settings"; Check Disk's summary is one sentence a line; and a USB stick whose
  SMART data cannot be read is logged as a warning, as the SMART table shows it.

- **One way to show a size** - Every size the app shows uses one style: "512 B", "1.5 KB", "4.88 GB", "7.28 TB".
  The AI page said "(3 KB)" for 3.5 KB, the backup wizard "4.9 GB" and "0.0 GB" for profiles the restore showed as
  "4.88 GB" and "252.1 KB", and Advanced Search's file details "242 bytes" beside its list's "242 B". Messages,
  progress bars and the log give sizes the same way.
- **Grayed menu entries look grayed** - A menu entry that cannot be used now shows its label in the disabled color
  in every menu and context menu (Partition Manager's "Convert Dynamic Disk to Basic" on a basic disk looked as
  usable as its neighbors), and so does a row of a list, table or tree that cannot be used (File Explorer's
  command palette listed "Compare Panes - Enable dual pane first." as dark as the commands that run).
- **Drop-down lists show their entries whole** - The AI page's pickers open as wide as their longest entry and
  stay inside the window, and a name too long for the field ends in "...".
- **Every tab icon reads on its tab** - In the light theme, AI Assistant, Help and Support, About, Partition
  Manager, Email Tools and Network Management are drawn in darker tones, Help's question mark and About's "i" are
  bolder, and Network Management's outline is a whole pixel wide. In the dark theme, Partition Manager and Network
  Management are lighter, Backup and Restore's arrowhead is a lighter blue and Benchmark and Diagnostics'
  stethoscope tube is drawn in light gray. Panel headers follow the theme too.
- **The selected tab shows its icon whole** - The selected tab drew its icon as a flat white silhouette, which lost
  every line inside it. It now shows the icon's own drawing, in the colors every other tab shows it in, and is
  filled like the page under it with a blue outline, so the icon reads on it in both themes.
- **The About tab says what was tested** - It said Partition Manager had not been tested through the app on real
  hardware. It now says what the certification of this version found, in its words: what ran on virtual machines and
  virtual disks, the two real disks some operations were tested on, and the limits (internal SATA drives were not
  tested; SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize). Back up before changing a disk. Of
  Apple's file systems it says only what that evidence was: on earlier code (June to August 2026), S.A.K.'s HFS+
  and APFS write engine was validated with Apple's own tools.
- **File system support says plainly what is not available** - Partition Manager's Properties said XFS format and
  repair "remain blocked until the bundled tools have been tested" and listed xfs_repair as a required bundled tool,
  and Btrfs listed btrfs; neither ships. They now say these are not available because S.A.K. Utility includes no XFS
  or Btrfs tools. HFS+ and Linux swap limits no longer promise later testing, and ext says that writing files inside
  an ext volume is not available.
- **Readable download line** - The Windows and Linux ISO downloads' "Downloading..." line is the app's success
  green, readable in both themes.
- **"Wi-Fi" and "network adapters"** - Wi-Fi is spelled one way everywhere (the Network Management tabs, the
  adapter list and the restore wizard said "WiFi"). The backup and restore pages that keep every adapter's settings
  say "network adapters", not "ethernet adapters", and the backup's button is "Scan Adapters". The restore's plan
  no longer counts Wi-Fi and Bluetooth adapters as "Ethernet adapters", and its welcome page, the backup's log and
  the restore's messages say "network adapter settings" for the same settings.
- **Columns size to what they hold** - Names are no longer cut beside half-empty columns in the backup and restore
  wizards, Advanced Uninstall's Publisher, the SMART table and the Vulnerability Scanner; check-box columns are
  narrow. The Vulnerability Scanner shows the published day ("2009-04-24") and its recommendations whole.
- **Store apps name their publisher** - Advanced Uninstall names a Store app's publisher as the Store does instead
  of its certificate ID ("CN=5699BA41-...").
- **One primary button per page** - File Organizer, Duplicate Finder, Application Management, Quick Partition and
  the email file scan have one strong button, the one that does the page's work. Image Flasher's Settings and Back
  are secondary, its steps have a row of their own above the Log switch, its pages are only as tall as they need,
  and the erase confirmation's Yes is red.
- **File Explorer** - The details pane's text, headings and preview start at one inset. A path wraps after a
  backslash rather than inside "SAK-Samples", and copying it still gives the path as it is. Only the active pane's
  footer says "Active pane". Advanced Search's preview is set in a fixed-width font so its line numbers line up.
  Compare Panes lists only what differs. The view menu's Dual Pane shows a tick while two panes are open (its
  icon used to stand where the tick goes, so it read the same on and off).
- **Partition Manager** - The Copy Disk and Migrate OS bars name partitions without a letter ("EFI", "MSR",
  "Recovery", "Partition 5") instead of "*:", and the review names disks `Disk 1 (\\.\PhysicalDrive1)`.
  Resize/Move says what a move does once. Space Analyzer hides a Type column that says the same on every row.
  Copy Partition's review says a raw device or image target is "as large as the source", not "custom/unknown".
- **One inset on every page** - Benchmark and Diagnostics, the network adapters and tools, Wi-Fi Manager, File
  Organizer, the Vulnerability Scanner and App Installation's two tabs now start their group boxes and tables 12 px
  inside the page, as the other pages do.
- **Smaller fixes** - Check Disk says one sentence per drive. Power settings name Windows' "High performance"
  plan as Windows does. The AI status bar says "Last turn" and "Session". The workflow pane names a workflow once.
  The ISO builds list always shows four whole rows. The flasher settings have one field column and give each unit
  once. The restore's last step has its two options one width. Benchmark scores name their baseline one way, CPU
  lists its results one a line, and a score bar is blank until there is a score. Diagnostics says a drive's
  temperature is "not read yet" until Scan SMART has run. A finished backup leaves only Finish. Email search says
  "results" as its list does, and the backup's Wi-Fi scan says "Found 1 saved Wi-Fi profile" without a stray full
  stop. The File Explorer sub-tab no longer posts to the status bar while another sub-tab shows.

- **Counts read as words** - "1 drive(s)", "9 package(s)", "3 item(s)" and about 260 more messages now say
  "1 drive", "9 packages", "3 items", across every panel, the AI assistant's results and the log. Labels with no
  count say what they mean ("Target drives", "Export formats").
- **File Explorer's Details wrap long paths** - A long Path or Capability line was cut at the pane's edge behind a
  scroll bar. Each line now wraps where it must, a path included, and selecting and copying it gives the path
  exactly as it is.
- **The BitLocker key picker opens on This PC** - It opened in the app's own folder, showing its Qt folders first.
  It now opens on This PC, the drives side by side, and takes only a folder on a disk.
- **One way to place dialog buttons** - The Wi-Fi QR dialogs put Cancel last, as every other dialog does, and their
  Browse buttons are secondary, so the action is the one primary button. Batch Uninstall's Remove Selected and
  Clear Queue are secondary beside Start Batch Uninstall, and its header says "1 program".
- **Lighter tab icons are easier to see** - In the light theme, the Benchmark and Diagnostics, Application
  Management, Image Flasher and Backup and Restore tab icons are drawn in darker tones so they read on the tab, and
  Benchmark and Diagnostics' stethoscope and Backup and Restore's arrow are drawn thicker so their lines do not fade
  at tab size. The dark theme keeps its drawings.
- **Partition Manager** - Resize/Move grows to fit its Support line when it wraps, so its second line is no longer
  cut. Copy Disk's Target bar names the copy ("Copy of Disk 1") when the target is much larger than the source,
  instead of a sliver with no name.
- **Map Users shows whole names** - A table's rows are as tall as the combo boxes in them, so "Morgan" and "Merge"
  keep their descenders.

- **File Explorer no longer deletes its View menu while you use it** - Every selection change rebuilt the View
  menu, deleting its entries and the item size slider even while one of them was running (a selection change
  during a View choice, or a listing arriving while the slider was dragged). That is the cause of a heap
  corruption crash a test run caught. The menu is now built once and kept up to date. Clicking a breadcrumb segment
  or a collapsed-path entry no longer deletes the button being clicked, and the Sort menu no longer keeps a hidden
  copy of its "Group by" menu each time it opens.
- **Storage Health names every drive** - A drive smartctl cannot read (a USB-bridged drive, or a standard user's
  run) shows its model and bus even when no hardware scan has run, and every drive's bus is spelled as the hardware
  inventory spells it ("NVMe").
- **Diagnostics** - Temperatures use the degree sign everywhere (the SMART table and stress results said "degC").
  CPU Benchmark has a Score line like Disk and Memory. The Disk I/O drive box says "Run Scan Hardware first" before
  a scan. A running stress test says so in the status bar.
- **AI Assistant** - Disabled button icons look disabled in both themes (some vanished, some looked enabled). Its
  drop-down lists are as wide as their entries and no longer run past the window. The workflow pane's headings are
  the pane's size, its Close button is the secondary color, and the workflow picker has the pane's width. The AI
  status in the status bar ends in "..." when squeezed, with the whole text in its tooltip.
- **Network Management** - "Disconnected" reads whole in the adapter list. A finished port scan says so in the
  status bar.
- **Backup and restore wizards** - "Select Users to Back Up". Map Users shows "Merge Into Destination" whole. Sizes
  use one format on each page and in the summaries. The restore Wi-Fi page says once that a backup has no saved
  Wi-Fi profiles, and spells Wi-Fi one way. The last step's two options sit beside their labels. Installed
  Applications names a Store app's publisher ("Microsoft Corporation", not its certificate subject). Ethernet
  settings show addresses whole.
- **Image Flasher** - A raw flash shows its step in the status bar, and its progress bar ends with the run. The
  Windows ISO download bar shows tenths below 1%. "1 drive available". The settings dialog has one primary button.
- **Vulnerability Scanner** - The Findings table fits the window, wraps long recommendations, and says what to do
  while it is empty.
- **File Explorer and Advanced Search** - The file list and sidebar select in the same color as every other list.
  The preview caption gives sizes as the list does ("242 B"). Advanced Search shows metadata dates as
  "2026-11-06 18:02" and an incomplete search's message fits the status bar.
- **Partition Manager** - Convert MBR/GPT names the disk and its present partition style and starts on the other
  style. The optimize and BitLocker dialogs have one primary button. Quick Partition's count reads "Partition
  count". The operations list no longer hides its last entry behind a scroll bar.
- **Smaller wording** - Package confirmations, Space Analyzer and the drive list say "1 package", "1 file",
  "1 drive". Administrator prompts no longer say the requirement twice. Email Tools' file scan gives sizes as the
  rest of Email Tools does.
- **A restore that ran to its end says so, step by step** - A restore that brought back every file and could not
  apply one network setting read "Restore failed" and "Restore Stopped". It now reads "Restore Finished with
  Problems", says how many files and network settings were not restored or applied, and its summary lists the
  network settings on lines of their own instead of counting them as file errors. When netsh refuses a setting,
  the log gives netsh's own words. A console program the app runs no longer fails because the console host Windows
  starts for it is still closing (on a slow PC that made netsh fail after doing its work).
- **The back arrow is gone from every wizard page in the light theme** - Partition Manager, backup and restore
  wizards drew a gray back arrow over the page title in light. The earlier fix looked for the arrow by a class
  name it does not carry, so it never found it.
- **Partition Recovery refuses a place that holds a partition now** - The Candidate Restore page says in red why
  an offset and size cannot be written back (it overlaps a partition the disk has now, or runs past the disk's
  end) and keeps Next off, before the queue and the helper check it again.
- **Convert Dynamic Disk to Basic only for a dynamic disk** - On a basic disk it is grayed out in the ribbon and
  the disk's menu, and says the disk is basic; its window no longer opens and talks about a dynamic volume.
- **Offline Deploy fits its window again** - A failed package's reason, with its download address, made the page
  about 2200 px wide and pushed its buttons off screen; it wraps now. Offline bundles take adobereader again: its
  script names a checksum variable in another letter case, which PowerShell ignores and S.A.K. did not, so every
  bundle refused the installer as altered.
- **Public Release lists public Windows releases** - The Download Windows ISO window's Public Release list showed
  Insider Preview builds first, and with one picked the Edition list could start on "Microsoft Store Inbox Apps".
  It lists only the public releases, and Edition starts on Pro, else Home, else on nothing.
- **Drive types are the bus Windows reports** - Storage Health typed an internal NVMe drive as SATA and an NVMe
  drive in a USB enclosure as NVMe; Erase SSD called that USB drive "ATA/SATA SSD". They read NVMe, USB and
  "SSD behind a USB adapter".
- **Leftovers of programs that record no install folder** - Notepad++ records none, and its uninstaller's kept
  settings folder was not found, so no Leftover Items list appeared. The folder its own uninstaller sits in now
  names it.
- **Leftovers of programs installed from an MSI** - Notepad++'s MSI build ("Notepad++ (x64)") records no install
  folder either and is removed by msiexec, so after uninstalling it the scan found nothing. Before the uninstall
  the app now asks Windows Installer where the program put its files. A folder named like the program without
  "(x64)", "(x86)", "(64-bit)" or "(32-bit)" is also listed, as Risky for you to check, never ticked or cleaned
  automatically, and not at all while another installed program has that name.
- **The log reaches its file as it is written** - The session log stayed at 0 bytes until the app closed, so a
  crash or a forced close lost it.
- **Smaller fixes** - A stress test you stop reads "STOPPED", not "FAILED", and every finished run shows its whole
  length and ends the status-bar bar. A disk scan that found no disks says why on the page and the status bar. The
  Windows USB waits three minutes for Windows to show its new partition, shows the wait, and says what to do when
  it never comes. A command-palette match that cannot run yet is listed grayed with what it needs, and Dual Pane
  shows a check while two panes are open. The Log switch is a named check box for screen readers. System Inventory
  Report says in the status bar when no folder was chosen. Email Inspector's item list is wider. Advanced Search's
  preview and File Explorer's dual-pane status use backslashes. Actions that move no bytes no longer end "(0 bytes
  in 169s)". The backup summary says "Items skipped (filters and Windows links)", which is what it counts. Resize/Move
  no longer shows an empty Status row. Download & Build asks UUP dump for its file list once more after a passing
  service error (HTTP 400, 429 or 5xx). The Apply review and Copy Disk bars draw no partition narrower than 24 px.

- **Screenshot Settings saves each page as itself, captures Installed apps and Gaming, and says when a PC has no
  Wi-Fi** - On a slow PC most of its pictures were of the wrong page: a page drawn half way was taken as drawn, and
  the rest of it was saved under the next page's name (in a test virtual machine, 2 of 14 pictures showed their
  page). Each page is now opened in a Settings window of its own, from Settings' About page, and saved once it has
  stayed the same for 8 seconds; About is checked in two windows before the first page. The run does not start while
  Settings is open, and says so. Two of its Settings links were not pages, so Installed apps and Gaming failed after
  three tries: every link is now one Microsoft publishes for Windows 10 and 11, with Windows 11's other name tried
  next, and Gaming captures Game Mode. A page that Settings never opens is reported as one this Windows does not
  have, and nothing is saved for it. On a PC with no Wi-Fi adapter the WiFi page is left out and the result says so;
  neither counts as a failure. "1 monitors" reads "1 monitor", and the report names its folder with backslashes.
- **One look for buttons and cards** - Close, Cancel and No, which only leave a dialog or message, are the plain
  secondary color everywhere, as are a wizard's Back and Cancel; the button that does the work keeps the blue. The
  Backup and Restore, Image Flasher and Help cards share one layout: a centered title under a 48 px picture.
- **Tab icons read in both themes** - The File Management and Email Tools tab icons were faint, and in the dark
  theme File Management's lines all but vanished; both are drawn again, with a dark-theme drawing where the light
  one does not show. Selected, the Help and About icons keep their question mark and "i" instead of becoming plain
  discs. The Linux ISO card's black penguin is drawn in light gray in the dark theme. Icons follow a theme change
  at once.
- **SMART and the hardware list name each drive** - The SMART table names each drive by its number and model
  ("PhysicalDrive0 (VBOX HARDDISK)"), so drives of one model can be told apart, takes an unreadable drive's model and
  bus from the hardware scan, and each warning under it starts with the drive it is about. The Battery row no
  longer shows a virtual machine's battery index as a name ("1 - health unknown").
- **Smaller fixes** - Calendar chips show the subject first, then the time. Email Tools' item count is on a line of
  its own, so the Folders pane keeps its width whatever the count says.
- **Checks that read back what was written read the drive, not Windows' memory** - Straight after a copy, Windows
  still holds the file in its cache, and a check that reads it from there proves only what was written. On a test
  PC the Windows install USB's check read a 2.8 GB part back in 0.5 s from the cache, against 44 s from the stick.
  The Windows install USB's final check, the backup's check of each stored file, the restore's check of each
  restored file, and the read-back after copying a disk, cloning a partition or making or restoring an image now
  read with Windows' file cache bypassed, so a slow or failing drive shows as one. Image flashing already did.
  On the test PC's stick the Windows USB's check now takes under 3 minutes for both parts.
- **Property lists show their whole labels and values** - Inspect, Properties, Disk Defrag, Manage BitLocker and
  Erase SSD cut their labels and values ("Raw target ...", "Optimizatio...", "This is not an ATA Secure ..."). The
  label column now takes its longest label, values wrap, and each value's tooltip holds it whole.
- **Reports in the log keep their columns** - The power plan and Check Disk reports, and a dry run's script, came
  out in a proportional font wrapped to the window, so their borders fell apart; they are set in a fixed-width font
  that does not wrap. Quick action lines no longer carry a second timestamp.
- **Smaller fixes from the screenshot review** - A Linux ISO download shows tenths of a percent below 1%. The
  partition table's header reaches the edge. Copy Disk's bars draw no broken label in a sliver, and Create
  Partition's handle no longer splits its label. File Explorer's Properties, Safety and Evidence scroll as one
  column, and its paths, Advanced Search's results and File Organizer's target read with backslashes. The Address
  Book shows its Company column. The duplicate summary uses one size unit. Benchmark groups share one layout, and
  the suite's steps line up. A finished search leaves no busy bar. Several forms line up their fields. Empty lists
  say what goes in them. A Store app's publisher reads as a name, not a certificate subject. Uninstall's program
  colors have a key, its Uninstall button is the danger color like Force Uninstall, and a registry key shows
  whole. SMART says one thing for every drive it cannot judge, and why. Today's week header, a workflow's name and
  the Wi-Fi Password row read as they should.
- **A Windows install USB starts UEFI PCs** - The USB was one NTFS partition, and UEFI firmware reads FAT32, so a
  Windows 11 PC with Secure Boot did not start from it, while the app reported success. The USB is now one FAT32
  partition (32 GB at most on a larger drive, active for BIOS PCs too). An install.wim of 4 GB or more is split by
  Windows' own DISM into install.swm parts, which Windows Setup reads; an install.esd that large is refused. The
  final check reads the drive back: FAT32, the UEFI boot file, and every part's hash.
- **Partition Recovery never offers a partition that is there now** - The scan reported any boot sector at a
  1 MiB step that did not start a live partition, so one stored inside a live partition, or a lost volume that would
  run into one, read as a candidate. Each finding now says whether it is a live partition, inside one, running into
  one, or a real candidate, with the size its boot sector gives. A live BitLocker volume is named BitLocker: its boot
  sector is shaped like FAT32 and was logged as FAT32. Writing a candidate back over a live partition was already
  refused when it was queued and again before the write; both checks now have tests.
- **A Windows install USB no longer fails at once on a busy PC** - Its check that the target disk is safe to erase
  gave Windows 5 seconds to describe the disk, and a cold PowerShell took 5.9 s on a busy PC. It waits 30 s, and
  when it cannot answer the message says why (no answer in time, or what Windows said) and that the drive was not
  changed, instead of warning that the drive may be left unusable.
- **Verify System Files gives DISM time, and shows how far it has got** - DISM's component store scan had 10 minutes
  and timed out on a slow disk after SFC had passed, and the run said it failed. It has 30 minutes and shows its
  percent. If it still does not finish, the result says SFC's verdict and that the DISM scan did not finish, as
  incomplete rather than failed. When DISM finds damage it cannot repair without a source, the result says so and
  quotes DISM's error; it said DISM "did not complete a component store assessment".
- **The status bar keeps a running job's message** - A message about work in progress ran out after 5 seconds and
  left "Ready" beside a progress bar at 5%. It now stays until the work ends. A Windows install USB's steps reach the
  status bar too; they showed only on the page, and the status bar read "Ready" for the whole run.
- **Dark theme: AI context chips and search matches are readable** - A color already chosen for the theme went
  through the light-theme aliases a second time, so the chips' labels took their own fill color. Advanced Search
  marked matches with a yellow or orange fill under light text; the text on a match is dark now.
- **Canceling a Linux ISO download removes the partial file** - The .iso and its .aria2 file stayed if the dialog
  closed before the download's end was processed. Answering Yes to overwrite an existing file now replaces it.
- **BitLocker Key Backup and Screenshot Settings say what they saved** - The result was only in the log. A box now
  says what was saved and where, or what failed.
- **A killed disk benchmark leaves no test file** - The benchmark's file is removed by Windows if the app is killed,
  and a file an earlier killed run left is removed at the next run.
- **Smaller fixes** - Network adapters with no link show no speed instead of 18446744073709 Mbps, and "Disconnected"
  fits its column. The Benchmark Drive list names a volume by its own size. The restore page's header and Cancel
  buttons show that it ended. Close Programs First names the program to close and says when it runs in the
  background with no window. A package whose installer no longer matches its declared checksum says the upstream
  package is at fault. Application data paths use backslashes.

- **The Backup Wizard backs up again** - Its Backup Settings page showed Finish, which closed the wizard with nothing
  backed up. It shows Next, to the page with Start Backup. A backup no longer calls itself incomplete because of the
  hidden links Windows makes in every profile, such as Documents\My Music: every backup on every PC did. Any other
  link is still not followed and still counts as left out. The log no longer shows the start and the outcome twice.
- **Partition Manager scans a PC with many drive letters without administrator rights** - Windows makes a normal app
  wait about 5 seconds per volume before refusing to say whether it is BitLocker-locked, so a PC with five or more
  drive letters ran past the scan's time limit and listed no disks. A scan without administrator rights no longer
  asks, and those details say "Unknown until Apply" as before.
- **Disks are listed in number order, and each one's media type is its own** - A dynamic disk was listed last, below
  the others. Disks with the same model name all took the first one's media type, so an SSD could read as
  "Unspecified" and Erase SSD refused it.
- **Manage BitLocker shows whether a volume is protected or locked** - Without administrator rights it said "Unknown
  until Apply" and could not offer Unlock. Opening it now reads the volume with administrator rights, which is one
  Windows prompt, and then shows its state.
- **Restore Disk Image works** - It stopped every time with "Target disk size is unknown". The disk table now carries
  each disk's size.
- **A Windows install USB gets a drive letter** - When Windows gave the new NTFS volume no letter, the build stopped
  with "No drive letter appeared". The app now assigns one.
- **Flashing an image leaves the stick usable** - Taking a stick offline before locking its volumes made the flash
  fail with "Failed to delete mount point" and left the stick without its letter; the volumes are now locked first.
  After a flash, the stick could stay offline because the app tried to bring it back while it still had it open; it
  now lets go first and tries again, and Flash Complete says how to bring a stick back if it is still offline. The
  write speed no longer reads "0.0 KB/s".
- **Download Linux ISO downloads GParted and SystemRescue, and shows its progress** - SourceForge refused the download
  because the app said it was a web browser; it now names itself. Progress stayed at 0% with no size or speed for the
  whole download, because the app could not read aria2's progress lines.
- **Partition Manager fixes** - Browsing an ext partition no longer fails with "Unable to read ext inode". The
  recovery scan's findings go to the log, not the status bar, and it no longer lists a partition that exists as a
  lost one. Data Recovery, Disk Benchmark and Make Bootable Media no longer need a disk selected first. The Migrate OS
  wizard no longer picks a target that is too small. A disk's partitions and free space are listed in the order they
  lie on the disk. The Partition Recovery wizard's write-back cannot finish until its "I understand" box is ticked,
  like the migrate and copy wizards.
- **Check Disk Errors names what it did not check** - A FAT32 drive, which Windows cannot scan this way, was reported
  as a failed scan with no detail. It is now listed as not checked, with the read-only command to check it.
- **Fixes the review capture found** - Advanced Uninstall keeps your ticks when you change the search, and marks an
  app that is only provisioned for new accounts. An offline bundle names each package that failed and why, and its
  progress bar finishes. Screenshot Settings captures the Settings window a person sees, not a blank picture, waits for
  each page to be drawn, where every page after the first was a picture of the page before, and calls a blank
  picture a failure. Advanced Search names each file it could not read, and its folder tree starts
  closed. File Explorer selects the drive or folder in the sidebar that holds a path you type. A SMART warning names
  the drive, and one behind a USB adapter says so. Hardware inventory shows uptime, and says "Unknown" for battery
  health Windows did not report. A temperature or SMART value nobody read says "N/A", not 0 degrees or "--". A port
  scan reports an open port's connect time, which no longer exceeds the timeout.
- **A stress test ends on time, Stop ends it at once, and the window keeps answering** - A 1-minute run took 266 s
  to stop or never stopped, Full Suite's stress step never finished, and on a real PC the window stopped answering
  while it ran. The stress jobs ran on Windows' shared thread pool and filled it. Windows also delivers incoming
  calls such as UI Automation's through that pool, and Qt reads a child process's output through it, so the
  temperature reading the run's clock waited for every 5 seconds never returned. Each stress job now has a thread of
  its own, and the temperature is read on its own thread, so nothing the run's clock does waits on a process. The
  CPU benchmark's parallel pass no longer fills the pool either. A memory pass still checks every 8 MiB. The stress
  threads now run at idle priority, never boosted, as burn-in tools do: on a lab PC Windows ran the below-normal
  ones 2 steps higher while the app was in front, above every below-normal process, and a program started from one
  took 19 to 35 seconds. The run still uses every cycle nothing else wants.
- **SMART says FAIL only when the drive does** - A drive with 16 pending sectors read FAIL while its own check
  passed. FAIL now means the drive's own verdict: its SMART self-assessment failed, a value is past the threshold the
  drive sets, or an NVMe SSD's spare is below its own threshold. Sectors, wear and errors the drive counts read WARN.
  Point at the Health value to see the reason, which the JSON report also carries.
- **Thermal Monitor reads the sensors a PC has, and says why it has no reading** - On a lab PC it said a bare N/A
  for every sensor. One USB NVMe enclosure took 12 to 17 seconds to answer a request for its counters, with no
  temperature, so every reading ran out of time, even for the two drives that report 36 and 43 C. Each request now
  has a 2 second limit, and a drive that gives no reading is not asked again until a drive arrives or leaves or a
  hardware or SMART scan runs. It is remembered by its unique ID, not its disk number, so a drive plugged in under
  the same number is asked. Asking that enclosure again on every reading also slowed a disk benchmark on it about
  13 times, past 9 minutes. A sensor without a reading now says on its bar "needs administrator rights", "not
  reported by this PC", "did not answer in time" or "could not be read". A thermal zone Windows calls "not supported" reads as
  not reported, not as a failure. Without administrator rights it also reads the PC's thermal zone through the
  counters any account may read. A disk that refused a standard user blanked every reading, CPU and GPU too; it now
  has its own line. A drive temperature Windows does not report comes from the last SMART scan.
- **Partition Manager's disk map is whole again** - The Log switch's row took the map's height, cutting the last
  disk's tile. The legend now shares that row, and the map gets more of the window. Size-bar labels take the color
  that reads on their fill, where a dark label sat on the green and orange bars at 3.5:1. The wizards lost a gray
  back arrow that sat on the first letter of each page title, and every page has a subtitle, as in the backup and
  restore wizards. The Migrate OS review scrolls instead of cutting off its last lines, such as a "Blocked:" reason.
  The resize preview shows its "Max online" row, and both wipe dialogs start their acknowledgment at one indent.
- **Manage BitLocker offers only the action that applies** - A protected volume offered Suspend and Resume together.
  Suspend is offered while protection is on, Unlock while the volume is locked, and Resume while protection is
  suspended, which now reads "Protection suspended". A suspended volume could not be managed at all before.
- **Check Disk Errors counts the drives it names** - The summary said "0 could not be checked" under a FAT32 drive
  it had just named as not checked. It now counts it, and the result names it, such as "(U: is FAT32)".
- **Backup and restore show their end** - The restore log printed its summary twice, its file bar stopped part way,
  and "Current:" never moved; the backup's current-operation bar kept moving after it finished. Both now fill their
  bars, say Done, and their subtitles say the run finished.
- **Smaller fixes** - Advanced Search's previous and next match buttons show their arrows. Editors in table cells
  (Quick Partition's labels and sizes, the restore wizard's user mapping, saved Wi-Fi passwords) and the AI
  assistant's context chips get their whole cell instead of being cut through the middle, and a chip names a
  workflow's instruction once. Input prompts are wide enough for an API key or a GUID, and wrap their question.
  Advanced Uninstall no longer leaves a 0% bar in the status bar. A status message leaves with the sub-tab that sent
  it. The calendar's status filters read at AA contrast in both themes. Traceroute says "1 hop", and the About page
  uses one dash style. The saved Wi-Fi networks table has no row numbers, the attachments browser's and the item
  list's headers fit their columns, the Windows and Linux ISO save paths use backslashes, and the Linux ISO download
  says it is ready once a distribution is chosen.
- **Check boxes show a tick, and the theme draws every state readably in light and dark** - A checked box was a
  filled square with no tick, the Windows picture of "partly checked"; it now has a white tick, a partly checked box a
  dash, and a chosen option a white dot. Selected text in a box is readable, disabled boxes look disabled,
  placeholder text and status colors reach WCAG AA contrast, a selected row is one shade in every list and table, and
  spin boxes are as tall as the combo beside them. In dark, plain buttons keep their blue fill, progress bars and the
  calendar use dark surfaces, and status, error and accent colors have their own dark shades.
- **The Log switch is in one place on every tab** - At the bottom left of the tab, under the sub-tabs where a tab has
  them. Image Flasher's Settings, Back, Next and Flash! stay in view at any window height.
- **Plain text in the window** - One dash style, no stand-in tags such as "[x]" or "(!)", counts that agree with
  their noun ("1 hop"), and dates such as "November 4, 2026" in About.
- **Fixes the review found** - The email calendar no longer fills later days blue or hides its grid in work hours;
  Space Analyzer sorts sizes by bytes; the format dialog hides whole rows and shows its whole confirmation; Quick
  Partition rows fit their editors; the disk map legend and the before-and-after bars use the map's colors; the
  Email Inspector shows one header; Run Details reads as text; Wi-Fi's Delete Selected needs a selected row; Image
  Details values sit next to their labels; a listening connection's state no longer draws black in dark; File
  Explorer lists drives as "Local Disk (C:)", folders you pick show with backslashes, and install dates read as dates;
  the Partition Manager wizards keep one look in light and dark, the one the backup and restore wizards use; and the
  email ribbon's Attachments button no longer shares its screen-reader name with the Attachments tab.
- **Partition Manager works from an app that is not running as administrator** - Windows lets only an
  administrator ask whether a volume is locked by BitLocker or marked as needing repair, so from a normal app
  every volume read as unknown and every Apply stopped. Scanning disks now never asks for approval, and those
  details say "Unknown until Apply". Pressing Apply raises the one Windows prompt, reads every disk again right
  before writing, and refuses there with the reason in a "Not Applied" window. Say no to the prompt and nothing
  changes, and the queue stays as it was.
- **Move, Allocate Free Space, Change Cluster Size, Primary/Logical, Volume Serial and Dynamic to Basic work on NTFS
  again** - Each backs a volume up first, from a Volume Shadow Copy. Since 2026-07-22 the copy tool could not open
  the path it was given, and the check after it stopped at a folder an administrator may not list. Every one of them
  stopped on NTFS before changing anything.
- **Dynamic disks show in Partition Manager, and can be converted** - Windows' Get-Disk does not list a dynamic disk,
  so one was missing from the table and Convert Dynamic Disk to Basic could never be reached. It now shows, marked
  Dynamic, with its volumes. It stays read-only to everything but that conversion, which refuses a volume that also
  lies on another disk.
- **A locked BitLocker volume no longer stops every Apply** - One locked volume anywhere on the PC stopped every
  batch, including the one that would unlock it.
- **Copy Partition works on a mounted volume, and holds it still** - It read a live volume, and always failed at the
  end of an NTFS one, because a file system hides its last sectors. It now locks the volume first and reads all of
  it, as Create Image does. A volume that cannot be locked, such as the one Windows runs from, stops with the reason.
  A read-only partition can now be copied.
- **Restore Recovered Partition leaves a partition you can read** - Windows blanks the start of a partition it
  creates, where the boot sector is, so a restored partition read as empty. The start now goes back as it was.
- **Data Recovery finds and restores from a drive or volume** - It called every complete scan of one partial, it
  could not restore anything from one because a device reads only in whole sectors, and on any NTFS volume it lost
  the first JPEG inside a false start in Windows' own tables. A whole-disk path now says why it cannot restore, and
  what to scan instead.
- **Convert MBR/GPT works on an empty disk in both directions** - An empty GPT disk was refused because of the small
  reserved partition Windows makes on it, and an empty MBR disk stopped with an error.
- **Copy Disk turns off the disk this PC runs from** - The wizard listed it as a target and refused it only after
  Finish. It now stays in the list, turned off, with the reason beside it, and with no other disk to copy to, Finish
  stays off and says why.
- **HDD defrag works on a hard drive whose name does not say so, and an SSD wipe warns again** - Partition
  Manager read every disk's media type from a place that has none, so no disk was known to be an SSD or a hard
  drive. Defrag was refused on a hard drive such as a Seagate Expansion Desk, an SSD wipe never said that a
  software clear is not a purge, and the SSD and HDD modes guessed from the drive's name.
- **Wiping or fully formatting a virtual disk file says why it cannot** - Windows does not allow a full format on a
  thin-provisioned disk, and said only "Not Supported" after the disk had been cleared. S.A.K. now checks first and
  nothing changes.
- **Tool buttons return before their dialog opens, on every panel** - 128 more buttons and menu actions now do what
  round 6 did for Partition Manager's sidebar, and a check stops a new one being added.
- **Partition Manager's certification now tests the app** - Its rows used to run Windows and VirtualBox commands, so
  they tested those. Each row now goes through the app's own request building, controller and elevated helper, from
  a client running as a standard user, and a separate tool reads the disk back. The result says what each row ran on,
  and the old rows and their evidence no longer count. The final run on these rows passed on 2026-11-10;
  `docs/PARTITION_MANAGER_CERTIFICATION.md` says what it ran on and what that covers.
- **Migrate OS works from a snapshot and fits the new drive** - It used to copy a running Windows disk byte
  for byte, so files could change under the copy, and it refused any drive smaller than the old disk. Each
  volume is now read from a Volume Shadow Copy snapshot taken at the start, and the EFI, reserved and
  recovery partitions are copied directly. The new drive gets a new partition table with its own identity,
  so both disks can stay attached, and its Windows partition grows or shrinks to fit. A larger drive gets
  the used blocks and then an extended volume. A smaller one gets a new volume filled by Windows' own DISM
  through a temporary image on that drive, and must hold the data, some room and that image; the wizard gives
  the number if it does not. The boot files, for UEFI or BIOS, and Windows' list of drive letters are rebuilt
  for the new drive, and this PC's boot order is left alone. BitLocker on the source is refused with the
  reason. If Windows cannot take a snapshot it stops and says so before writing anything, and a new check box
  on the Options page lets a technician copy the running disk anyway. Every snapshot is released, on failure
  too, and on Cancel Windows releases it within about ten minutes. Windows Recovery stays off on the new drive
  until `reagentc /enable` is run once there.
- **Boot Repair repairs the disk you select** - It only ever repaired the Windows that was running. Select
  any other disk, such as one pulled from a PC that will not start, and it now finds that disk's Windows and
  system partition, in either firmware mode, gives them temporary letters, rebuilds the boot files, sets that
  Windows' drive letter, and takes the letters away. This PC's boot order is left alone. It refuses the disk
  Windows runs from, a disk with two Windows installs, and a disk whose partition style does not match the
  mode, each with its reason. Selecting the disk Windows runs from still repairs the running Windows.
- **A failed Partition Manager job says why** - A script that stopped reported "Command exited with code
  1", with the reason only in the log. The message now gives the script's own words, so a refusal that wrote
  nothing reads differently from a copy that failed halfway.
- **Dialog buttons show whether they are on** - Every plain button in a dialog, such as Next, Cancel, OK and
  Finish, drew in the disabled gray whether it was on or not, so a Finish that was still off looked the same as
  a Cancel that was on. They now draw in the theme's button color, and in gray only when they are off.
- **A screen reader can read what Partition Manager's actions open** - Pressing a sidebar action, a context
  menu item or Apply through Windows' UI Automation, as a screen reader does, held every later UI Automation
  request until the dialog it opened was closed, so that dialog could not be read. The action now runs after
  the press returns.
- **Administrator tasks run from an unelevated app again** - Since 2026-08-02 each end of the connection
  between the app and its administrator helper checked which program was on the other end, and compared
  a path written with forward slashes against one written with backslashes. They never matched, so
  every task handed to the helper failed with a connection error. A run in a VM found it; no test had
  ever connected the two for real. The check now compares the file, and still refuses any other program.
- **Long partition jobs are no longer cut off** - Partition Manager stopped any one job after an hour,
  and most others after 10 to 30 minutes, whatever it was doing. A large wipe, clone, move or full
  format died midway, which left a wipe part done or a copy's target offline. Anything that scales with
  a drive or the data on it now runs as long as it needs, up to 23 days, and Cancel ends it. Jobs that
  only change a disk's layout keep a short limit, because running past it can only mean something is
  stuck.
- **The disk copy wizard offers only what the copy does** - Layout, Align partitions to 1 MB and Prefer
  GPT were read by nothing, though Layout changed the picture of the result. They are gone, and the
  page says the copy is byte for byte.
- **Data Recovery reads the whole source and keeps what it finds** - An image over 512 MB, or a scan
  reaching 2,048 files, ended with "scan cancelled" and threw away what it had found, and only the first
  512 MB of a volume was ever read. It now reads the whole source a piece at a time, stops at 100,000
  files, and gives you the list with a line saying why if it did not cover everything. Cancel keeps what
  was found so far. A source that will not open says so, rather than reading as nothing found.
- **A refused Partition Manager operation says why** - The status bar said only that a batch failed
  validation. A message now gives the reasons.
- **The log shows Partition Manager's results as text** - It showed raw HTML, cut to 4,000 characters
  per step. It now shows each step's result and its whole output, so a Dry Run shows the whole script.
- **Boot Repair finds its own drive letter** - BIOS repair named S: and never assigned it, so it failed
  on nearly every PC. UEFI repair did not check S: was free: bcdboot could write to whatever already had
  that letter, and the clean-up then took the letter away from it. Both now use a free letter, and BIOS
  repair gives it to the active partition and takes it away again.
- **Convert to NTFS answers its own prompts** - convert.exe stops to ask for the volume's label, and for
  leave to dismount, and no one was there to answer, so a labeled volume could not be converted.
- **Defrag agrees with itself** - The queue accepted a drive whose model name says it is a hard disk, and
  then the script refused it unless Windows reported it as HDD. Both now take either. SSD and NVMe are
  still refused.
- **Split puts the new partition next to the original** - It went in the largest free area on the disk,
  wherever that was.
- **Partition recovery scan finds Windows-formatted FAT** - It read only the OEM name, which Windows sets
  to MSDOS5.0 on FAT, so it missed them. It also checks for a boot signature, so stray text no longer
  counts.
- **Other Partition Manager fixes** - Create no longer offers GPT Apple APFS, which could never be queued.
  APFS encryption over 128 MiB is refused when you queue it, not when it runs. A read-only check's button
  says Check Now. Create Image over an existing file works after the save dialog's question. OS migration
  warns that it copies a running disk with no snapshot. Extend Partition Wizard is Extend Partition, since
  it is one dialog, and the wipe and full format text says what they do instead of "secure".
- **No more "certified" in Partition Manager and File Explorer** - Messages, capability lists and the About
  tab said certified. They now say what was done, or say nothing. No claim changed.
- **BitLocker keys can go to a FAT32 or exFAT drive, after a warning** - These were refused outright,
  which got in the way of a technician carrying keys across to another device. BitLocker Key Backup
  now says what such a drive means: it cannot restrict who reads files, so anyone with the drive can
  read the keys, and they should be moved somewhere secure and deleted from it. Cancel is the
  default and writes nothing. If you go on, the result and the log say the keys were saved and are
  not protected. The AI Assistant has no one to show this to, so it still refuses these drives.
- **A PST in Outlook's folder is backed up by default** - The one Outlook Data row in the backup wizard
  was unticked because an OST can run to tens of gigabytes and the mail server still has it. A PST
  kept in the same folder could be the only copy of that mail, and it stayed behind with the OST. There
  are now two rows: Outlook Archives (PST), ticked, and Outlook Cache (OST), unticked, each with its
  own size. The restore wizard lists them apart too. Older backups keep their one row.
- **The converter says what it left out, by message class** - Converting a store counted what was not
  mail as contacts, calendar items, tasks, notes and "other". The report now has a table of each
  class name and how many items had it, for each file, and the log has the same counts, so a smaller
  mailbox can be explained. Nothing from the items themselves is listed.
- **BitLocker Key Backup says where it saved through the helper** - Run through the elevated helper,
  its completion line left out the folder. It now names it, and any warning with it.
- **Distribution lists show who is on them** - Email Inspector read a distribution list's name and nothing else, so its
  card had an empty heading and no members, and exporting it to vCard counted as a failure. The card now shows the
  list's name and members, and the vCard carries them in its note.
- **Contact pictures reach the vCard** - A contact's picture was never read from the mailbox, so an exported vCard had
  none. It now does.
- **Notes, tasks and journal entries export clean** - The text of each ended in an invisible NUL character that went
  into every export of it. It no longer does.
- **Pictures stay in the message in exported mail** - In a converted MBOX or an exported EML, a picture
  the message's body shows sat beside the body, where a mail program could not find it. Checking a
  converted mailbox in Thunderbird showed the picture's alt text in the message, a warning about remote
  content, and the picture again after the message. It now sits with the body, so it shows where it
  belongs and is not listed as an attachment. An EML with attachments also kept its plain and HTML text
  side by side, so a mail program could show the message twice; it now shows one.
- **Restore Settings aims at the adapter you right-clicked** - On a PC with more than one network
  adapter, Restore Settings asked which adapter to apply the backup to with the first one in the list
  already chosen, whichever adapter you had right-clicked. It now starts on the one you right-clicked.
- **Long assistant chats and activity logs read faster** - Reading each line of a saved chat or activity
  log set aside 4 MB. They now read through one buffer per file, as the mailbox index does.
- **Non-English subjects in an MBOX** - Email Inspector read an MBOX's encoded headers as they stand in
  the file, so a subject or sender in another language showed as `=?UTF-8?B?...?=` and a search for the
  real words missed it. Subjects, senders, recipients and attachment names now show and search as their
  real text, in any character set Windows knows. A header that cannot be decoded shows as it is in the
  file. The raw headers view still shows the file's own text.
- **A large MBOX opens far faster** - Counting the messages in a 1.8 GB mailbox took over five minutes,
  because each line of the file set aside 100 MB to read into. It now takes about six seconds.
- **Has attachments in an MBOX** - The tooltip in the message list called nearly all mail attached,
  because it went by the headers alone. It now looks at the parts of the message, and agrees with what
  opening the message lists. The Has attachment filter uses the same answer.
- **Attachments and pictures in exported mail** - The MBOX and EML writers marked any attachment with a
  Content-ID as inline, which real stores give to ordinary files, so a mail program could hide it. An
  attachment is inline only when the message's HTML shows it.
- **All-day events on the right day** - Outlook stores an all-day event as midnight where it was made,
  in UTC, so an event made east of UTC with no time zone stored showed the day before and exported as a
  timed event. All-day events now show on their own date in the Calendar window, the item view, CSV and
  searches, and always export to ICS as a date.
- **Screen readers read status text** - Many status lines and captions told a screen reader their
  purpose in place of what they said: it heard "Access mode status" and not the status. They now read
  their text, with the purpose as their description. Pictures keep a name and gained a description.
  Controls in the dialogs that had no name for a screen reader now have one.
- **Email search filters** - Email Inspector's search has a Filters button, with From and To dates,
  Has attachment, and a type of item: Email, Calendar, Contact, Task, Note or Journal. They start off,
  and a search with none set works as before. They apply to the search box and to Search in This
  Folder, and with one set the text can be left empty to list what it matches. An MBOX holds only
  email, and says so if asked for anything else. The 10,000 result limit counts results after the
  filters, so a filter reaches items a plain search stopped short of, and the count now says when the
  limit was reached.
- **Attendees and repeating events** - Calendar items now read their recipient table, and the Calendar
  window lists each attendee with their address, part and reply. Repeating events read their pattern:
  the window says how an event repeats and marks it, and ICS export writes ATTENDEE, ORGANIZER,
  RRULE, EXDATE for deleted occurrences and a RECURRENCE-ID event for each changed one, in the time
  zone the series was made in. A pattern that cannot be read exactly is never guessed at: the event
  says so, and it exports as one event with a note in the log. The right-click Export Event as ICS
  now goes through the same writer, so it has the UID and DTSTAMP that RFC 5545 requires, and no longer
  doubles its line endings. The calendar CSV gains Repeats and Attendees columns.
- **Every real email converts** - The converter looked at folders, so email in Outlook's system folders
  was left out while a contact or appointment filed in Deleted Items was written out as mail. It now
  looks at what each item is, in every folder: real email converts wherever it lives, and everything
  else is left out and counted. Those system folders appear in Email Inspector's tree when they hold
  real email, and stay hidden when they do not. Export ALL Mail Folders takes the same emails.
- **NST files open and convert** - NST files, Outlook's cache of Microsoft 365 group mail, are
  accepted by Email Inspector, the Scan window and the converter, the same as an OST. A file with no
  messages says so rather than looking broken.
- **Journal entries** - Journal folders are listed and open like tasks and notes, with their type,
  start, end and length, and export to CSV by right-click.
- **Stop while a mailbox is being counted** - A Stop in the moment before counting began was forgotten,
  so the whole mailbox was counted and then announced as open while it was being closed. It now stops.

- **MBOX attachments read correctly** - A text file attached with a Content-ID was read as the
  message itself, replacing its real text, and was never listed as an attachment. Real mail has these:
  153 of one mailbox's 793 messages with attachments. A part that names a file is now an attachment. A
  name with non-English letters now reads back instead of coming out blank.
- **Speed test results stay on screen** - The result was written and wiped in the same moment, so
  the Log had the numbers and the Bandwidth tab was blank. iPerf3 had the same fault. A test you stop,
  or one that could not finish, now says No result instead of 0.00 Mbps, and a latency that could not
  be measured says unknown. A finished speed test now reaches the network report, which listed it as
  not run.
- **Reset Network says a reboot is required** - The status bar replaced the action's message with one
  that left that out.
- **Backup and Restore Settings work on non-English Windows** - The restore list read netsh's English
  words, so it found no adapters. They also stop saying Ethernet, since they work on any adapter.
- **Bridge Connections is gone** - It only opened the window Open Adapter Settings opens. Flush Cache
  no longer claims it needs an administrator. Diagnose opens Settings, Troubleshoot where Windows has
  removed its troubleshooter, and says so. F5 and Esc work on the Network Adapters tab.
- **The log opens beside the main window when it can fit** - Opening it moves a main window that
  leaves no room to the left, and narrows the log if that is enough. A maximized window stays put,
  and the log overlaps it.
- **The assistant refuses to write a Windows install ISO raw** - That does not boot. It points at the
  Image Flasher tab, which builds Windows install media.
- **Unattended Full Access asks first** - It is not in force until you agree, and declining goes back
  to the mode you had.
- **Workflows in Chat and Research say why a step is refused** - Send names the steps that need local
  tools before the workflow starts, and they no longer report that you declined them.
- **Exported AI reports are titled AI Session Report** - They all said PC Health Report, whatever the
  chat was about.
- **A healthy PC on non-English Windows is no longer told SFC failed** - SFC's verdict can only be read
  in English. The result now reads as unknown, quotes SFC's own words, and says it is not a failure.
- **Check Disk Errors says it skipped network drives** - It names each one it can see, and the report
  always says network drives are not checked.
- **Button names for screen readers and voice control** - 85 buttons had accessible names that did not
  contain the words on the button. Each now does, and the start-up accessibility check holds that.

- **Email Inspector now reads a whole Outlook file** - Tested on real archives, the reader hid every
  folder behind a block reference with a reserved bit set, which Outlook does write. On a 1.1 GB PST
  that was its two largest folders and about one message in seven. Those messages now list and open.
- **Calendar, tasks and contacts show their real details** - Events now go on the day they happen,
  with their end time and location, instead of the day the invitation arrived. Tasks show their real
  status and due date. The Address Book shows each contact's email, company and phone.
- **Tasks and notes can be browsed and exported** - Their folders appear in the Email Inspector tree.
  Right-click to export tasks as CSV or notes as text. The header always promised this.
- **Messages with only an RTF body now show their text** - This covers most calendar items, which
  previewed blank and could not be converted.
- **Attached emails are saved as real .eml files** - An email attached to another email, and an
  embedded object, used to come out as four meaningless bytes under the attachment's name.
- **A message's attachments keep one order** - They were listed in a different order, with different
  numbers, each time the app started.
- **MBOX mailboxes show their real count and size** - A six-message mailbox read as 65 messages and
  0 B. Contacts and Calendar stay off for an MBOX, Per page works, and the Attachments Browser finds
  its attachments. Scan finds Thunderbird's mailboxes, which have no file extension, and they open.
- **HTML, PDF and EML exports keep a message's pictures** - Inline pictures were dropped, leaving
  blanks. They now stay in the message and are not repeated as attachments.
- **The OST Converter converts a real mailbox cleanly** - It now converts the folders Email Inspector
  lists as mail. Contacts, calendar items, tasks, notes and system folders are left out and counted,
  not reported as failures. Unsent drafts convert. A partly failed file now reads Failed instead of
  Complete. Deep recovery works on its own. The date filter includes the whole end day. The Skip
  corrupt blocks box and the Items column are gone, because neither did anything useful.
- **NST files are refused with a clear message** - Both the Inspector and the converter say so. The
  converter used to accept one and report Complete with nothing in it.
- **A failed vulnerability feed no longer reads as a clean scan** - The status says Incomplete and
  Details lists the sources. A CISA match is dropped when NVD proves the installed version is not
  affected. The header now says what each button checks, since Scan Installed Apps never used GitHub
  or OSV.
- **Thin Bundles install from the app** - Install from Bundle demanded a packages folder that a Thin
  Bundle never has. The bundle's README also names the real place to install from.
- **Add to Batch Queue works** - It now ticks the program, which is what Batch reads. The scan level no
  longer mentions shell extensions, which the scanner does not look for.

- **GZ, BZ2 and XZ images really flash** - Every one of them was refused with "its uncompressed
  size could not be determined". The app now reads the compressed file all the way through before
  it touches the drive, which finds the real size and can take a few minutes on a large image. A
  damaged file or a compressed tar archive is refused at that stage, with nothing written. Quick
  verification also works on these images; it could never pass before.

- **Verify System Files reads SFC's answer** - A healthy PC reported "SFC did not complete a
  verification run" and Failed, because SFC's output was read in the wrong encoding. It now reports
  what SFC found. On a non-English Windows the app cannot read SFC's wording, so the run still
  counts as failed, and the message quotes what SFC said.

- **Check Disk Errors reports what the scan found** - It ignored the scan's result, so errors could
  read as clean. Each drive's entry now says no errors, fixed by Windows, repair recommended, or no
  answer. A drive gets 30 minutes instead of 30 seconds, and mapped network drives are left out.

- **Every quick action's detail reaches the Log** - The per-drive disk report, the Reset Network
  backup paths and per-step errors, the CBS log path and the power plan report were produced and
  never shown.

- **"All tests passed" means all of them** - The report's banner could say ALL TESTS PASSED after one
  hardware scan, or when no drive could be read. Fewer steps now read WARNINGS DETECTED, and the
  warnings name each step with no result.

- **Stress test says when its thermal limit is not working** - With no CPU sensor the screen showed
  -1.0 degC and gave no warning. It now says the limit is not being enforced, and the report says so
  too. The tooltip now says what the limit does: the test stops and reports FAILED. It watches the
  CPU only.

- **Windows install media is recognized by what is inside it** - A label containing WIN, or an image
  built with Microsoft's tools, was enough to erase the drive with the Windows writer and then fail
  on a rescue disc. The app now looks for the Windows install image inside the ISO. An ISO without
  one is written raw, and the confirmation says so. The final status no longer says "verified
  bootable", which nothing tested.

- **Clonezilla Live and Ventoy LiveCD download** - Both were listed and always refused. Clonezilla
  now reads its current release from its project's mirror. Ventoy's release-wide checksum file is
  accepted. ShredOS gets a default file name, and a download saved under any name now verifies; a
  different name used to fail after the whole download.

- **Drive health shows a drive it cannot read** - A SATA or USB drive that Windows refuses without
  administrator rights now gets a row, N/A health, and a line saying to run as administrator, where
  the table used to stay empty.

- **Disk benchmark and disk stress work on C: without administrator rights** - They wrote their test
  file to the root of the drive, which Windows refuses. On the Windows drive they now use the temp
  folder, on the same disk.

- **Smaller Image Flasher and diagnostics fixes** - Buffer Size starts at 64 MB, as its tip says; the
  old default was 4096 meant as bytes and read as megabytes, and older settings holding it are
  corrected. A refusal before writing says nothing was written, instead of warning that the drive may
  be unusable. A built ISO no longer adds a third dialog that always said Windows 11. A denied CPU
  temperature no longer blanks the GPU and disk rows, and the row showing the hottest drive is named
  Hottest disk. Export Scan Report writes the HTML it says it writes. The inventory report no longer
  prints two percent signs. WIC is no longer called Windows Imaging, and the Linux category reads
  Security & Pen-Testing.

- **Backups really hold application data** - The backup wizard's Application Data step recorded
  your choices and copied nothing, so browser profiles were not saved. They are now: each source
  you leave ticked is copied, compressed and encrypted like any other folder, and comes back on
  restore. Outlook signatures are on the list. Caches are left out, and sizes show what will
  really be stored. Saved browser passwords and sign-ins are protected by Windows for the old
  account and usually do not work elsewhere, so the page says to export them first. Both wizards
  ask you to close a program that holds this data open. A file still locked is named in the log,
  and the backup says it did not copy everything. A backup from an older version says it holds no
  copy instead of offering one. SSH keys are now something you tick yourself.

- **Restore wizard no longer crashes** - It crashed on the Select Folders page, on any backup with
  a folder ticked. Unticking a folder there also made the restore refuse the backup as damaged.

- **Restore verification works on compressed and encrypted backups** - It failed every file on
  these backups and put back what it had just replaced, so the restore reported failure. It is on
  by default. Keep Newer and Keep Larger also read the wrong date and size on these backups, and a
  restored file now keeps its original date.

- **Replace Destination and Merge Into Destination differ** - They did the same thing. Replace now
  overwrites files that are already there, and Merge follows your conflict setting. Neither removes
  a file the backup does not have. Picking an account now starts on Merge.

- **A restore has a last step** - It used to start on Next. The last page now lists what will
  happen to each person's files, and the button reads Start Restore. Anything that could stop the
  restore is settled there: the password (a wrong one is refused before anything changes),
  administrator rights, and programs left running. The Merge Configuration page is gone: its only
  control did nothing, and neither did Prompt User. The conflict setting on the last page is the
  one that works.

- **"Create New User" says what it does** - It makes a folder and no Windows account, so it now
  reads New Folder, No Account.

- **Backup wizard controls that did nothing now work** - Verify files after backup checks each
  stored file against its original, using SHA-256 rather than the MD5 the label promised. Warn if
  folder exceeds warns in the log. The three Exclude boxes on Smart Filters really keep or drop
  those files. The Next button no longer keeps saying Skip on pages with nothing to skip.

- **Backup destination starts empty** - The suggested folder was inside your own profile, which the
  same page refused. Browse now adds a dated folder inside the one you choose. A custom folder
  outside the profile is refused when you add it, not when the backup runs.

- **BitLocker Key Backup refuses FAT32 and exFAT** - Those drives cannot limit who reads a file, yet
  the permission step reported success and the keys were written open to anyone, with a log saying
  they were restricted. It now stops before writing and says why, and its prompt no longer suggests
  any USB drive. Its refusals now say the reason in the log rather than only that it refused.

- **File Organizer does what its buttons say** - Organize Files moved nothing until a setting was
  turned off, and Preview turned it back on. Now Preview previews and Organize Files organizes. A
  file that will not move no longer stops the others, and the result lists what moved and what did
  not.

- **Names in any alphabet** - A folder, a file or a person whose name uses characters outside the
  PC's language setting stopped File Organizer and Duplicate Finder with an error, and made the
  restore wizard refuse the whole backup as invalid. These now work.

- **Duplicate Finder shows every group** - It showed ten groups and file names without folders. It
  now lists every group with full paths, most wasted space first, up to 2,000 groups.

- **Advanced Search** - The Cache size setting did nothing and is gone.

- **File Explorer labels** - "Write certified" and "Certification Targets" now read "Writable,
  validated" and "Writable Mac Disks". Nothing about what the app can write changed.

- **Scan Users asks for less** - It requested account details it never read, which Windows can
  refuse without administrator rights. It now asks only for names.

- **Restore can reinstall applications** - The backup's installed-application scan now records a
  Chocolatey package for the applications it recognizes, and the restore wizard's Restore
  Applications page offers those installs. Before, every row said "(no match)". Recognition uses a
  built-in list and makes no network calls, so a backup on an offline PC records the same matches;
  an application the list does not know stays "(no match)". Installing asks to restart as
  administrator first, as App Installation does.

- **Image Flasher offers only what it can flash** - The file picker no longer lists ZIP or DMG. A
  ZIP archive or an Apple .dmg chosen another way is refused when you select it, with a message
  saying what to do, rather than after you pick a drive. A real .dmg used to be written raw, which
  left an unusable drive.

- **Network reports** - Network Diagnostics has a Generate Report button. It asks for technician,
  ticket and notes, then saves the results of the diagnostics you ran as HTML or JSON.

- **Email Inspector search shows its results** - A search used to report only a count. The matches
  now fill the item list and open like any other message; clicking a folder goes back to it.
  "Search in This Folder..." now really searches just that folder, and search also looks in
  recipients and attachment names.

- **APFS statements agree** - Partition Manager's properties said Apple-created APFS containers
  could not be written, while File Explorer writes them. It now says what the writer does. A Fusion
  or multi-device container, which the app had said it refused without checking, is now refused.

- **Help Wiki** - The Open Help Wiki button now opens https://sakutility.com/wiki.

- **About and release notes** - About no longer describes features the app does not have: reboot
  scheduling for locked files, converter output other than MBOX. The release notes are a short
  summary with links to the wiki and this changelog.

- **Shorter version numbers** - Versions now have three parts, so this release is v0.9.3. Older
  releases keep their four-part names.
- **Smaller download** - The package no longer carries files the app never loads: Mesa's
  software OpenGL renderer (20 MB), the Direct3D shader compiler, Qt's touch-input,
  network-information and certificate-only TLS plugins, and two unused Visual C++ runtime DLLs.
  The folder is 176 MB instead of 200 MB, the ZIP 89 MB instead of 99 MB.

- **User Migration's Settings button is gone** - Its thread count, MD5 verification and backup
  location were saved but never used by a backup. Settings that no longer exist are removed from
  `Utility.ini` when the app starts.

- **Two reports, two names** - The Diagnostics panel had two features called "Generate Report".
  The one that saves the results of the scans you ran (HTML, JSON or CSV) is now the Scan Report,
  with an Export Scan Report button. The one-click action that collects a live inventory of the
  PC into a text file is now the System Inventory Report (the assistant knows it as
  `action.system_inventory_report`). The Full Suite step that only gathers results is called
  Aggregate Results; it never wrote a report.

- **System Inventory Report asks where to save** - It used to write to a fixed `C:\SAK_Backups`
  without saying so. It now asks for a folder each time, starting in Documents, and the
  completion message gives the full path of the file it saved. Canceling the folder choice runs
  nothing. The assistant saves it to the chat session's artifacts, as before.

- **One quick-action runner for the whole app** - Backup and Restore's Quick Tools, the
  Diagnostics panel's System Maintenance buttons, Reset Network and the assistant's built-in
  actions now run one at a time on one runner. A quick action started while another is running
  waits its turn and says so ("Queued: ... - waits for ... to finish"); each panel shows only its
  own actions' progress and results. Administrator quick actions share one elevated helper, so
  several in a row ask for administrator approval once while the helper is still running (it
  closes itself after five idle minutes and when S.A.K. exits) instead of once per action. A
  canceled action says "Cancelled", a failure is reported once instead of twice, and warnings an
  action logs now reach the panel's log.

- **Screenshot Settings asks where to save** - Backup and Restore's Screenshot Settings wrote to
  a fixed `C:\SAK_Backups` without saying so. It now asks for a folder each time, starting in
  Documents, saves the screenshots and their report in a `SettingsScreenshots` folder there, and
  the completion message gives the folder's full path. Canceling the folder choice runs nothing,
  and a folder it cannot create stops the run before any Settings page opens. BitLocker Key
  Backup's completion message names its folder too.

- **No more assumptions that Windows is on C:** - Leftover cleanup protects the system folders
  where this PC keeps them (a Windows, ProgramData or Users folder on another drive is protected
  like a C: install's). Partition Manager's Rebuild MBR / Boot Repair rebuilds the boot files of
  the Windows that is running instead of a fixed `C:\Windows`. The email file scanner now also
  looks in `C:\Backups` and `C:\Email Backups`, which it used to skip.

- **The theme follows Windows** - One setting, Light / Dark / System, in the status bar's Theme
  button, saved in the portable `data/config/Utility.ini` and set to System on first run. System
  follows the Windows app theme while S.A.K. runs, title bar included. The Dark switch that sat
  beside every panel's Log switch is gone.

- **Borders instead of drop shadows** - Group boxes, cards and the (i) popups are outlined by
  1px borders; the drop shadow the app added to every group box, card and rounded panel is gone.

- **Shortcuts work inside the File Explorer** - Its own Ctrl+1..9, Ctrl+Tab, Ctrl+Shift+Tab and
  Ctrl+Shift+1 (Details view) did nothing because the main window bound the same keys; inside
  the explorer its keys act, everywhere else the main window's do.

- **The mouse wheel works like Windows** - The wheel scrolls the page under the pointer: a combo
  box, spin box or slider without focus no longer swallows it and changes its value, a tab bar
  no longer switches tabs, and the wheel never moves keyboard focus.

- **One S.A.K. Utility per folder** - Starting S.A.K. Utility while it is already running from
  the same folder brings the open window to the front instead of starting a second copy that
  shares its settings and data. Copies in different folders still run side by side, and Run as
  Admin still relaunches elevated: the administrator copy waits for the one that started it to
  close.

- **Windows ISO build messages match the converter** - The patched UUP converter never
  provisions AppX packages, so S.A.K. no longer blames AppX provisioning when it asks for
  Administrator or offers AppX workarounds when a conversion fails. It still needs
  Administrator: the converter mounts a virtual disk to service the Windows images with DISM,
  and the message now says so. The About box lists wimlib as LGPL v2.1+, the license of the
  wimlib 1.14.5 it ships.

- **Security updates to what ships** - Qt 6.10.3 is now Qt 6.12.0 LTS (6.10's support ended 2026-10-07). zlib
  1.3.1 is now 1.3.2 and liblzma 5.8.2 is 5.8.4, at the versions `vcpkg.json` pins, so local and CI builds link the
  same ones. The bundled Chocolatey 2.7.2 is now 2.7.5 (log4net 3.3.1 and 7-Zip 26.05), and iPerf3 3.21 is 3.22,
  which fixes a server use-after-free (CVE-2026-101283), authentication heap overflows (CVE-2026-101276) and a
  denial-of-service loop (CVE-2026-102253); the app runs iperf3 as a server. hfsprogs no longer carries an OpenSSL
  3.6 runtime, whose support ended 2026-11-01: `newfs_hfs` used it only for SHA-1, and `msys-crypto-3.dll` (5.4 MB)
  left the package.

- **aria2c built from source with current libraries** - The bundled downloader is still aria2
  1.37.0, now built here from its source with zlib 1.3.2, c-ares 1.34.9, Expat 2.9.0, SQLite
  3.54.1 and libssh2 1.11.1 instead of the 2023 official build's older copies. It keeps using
  Windows' own TLS and certificate store and needs no extra DLLs. The sources, the build recipe
  and the license texts ship in `tools/uup/aria2/`; `scripts/build_aria2.ps1` rebuilds it.

- **UUP converter on .NET 10, rebuilt from source in the repo** - The patched UUPMediaConverter
  is now built from current upstream UUPMediaCreator with its patch kept in
  `tools/uup/uupmc/`, by `scripts/build_uup_media_converter.ps1`, which reproduces the shipped
  executable bit for bit. It runs on .NET 10 (supported to 2028-11-14) instead of .NET 8, whose
  support ends 2026-11-10, and carries wimlib 1.14.5.

- **Windows ISO builds can finish** - The UUP converter looks for its ISO writer at
  `CDImage\cdimage.exe` beside itself, but the bundle had it one folder deeper, so the last step
  of every conversion failed. It also read an older `Settings.ini` that left six setup files off
  the media. Both are where the converter reads them now, and the unused `UUPDownload.exe` and
  .NET Framework `.dll.config` files are gone. `scripts/bundle_uup_tools.ps1` checks every bundled
  UUP file against a pinned SHA-256 instead of only checking that it exists.

- **Partition Manager names say what each disk tool does** - "Surface Test" is now "Scan File
  Systems" (it reads reliability counters and scans file systems; it never read the disk
  surface), "Partition Alignment" is "TRIM SSD Volume" (it runs Optimize-Volume -ReTrim on one
  volume), "SSD Secure Erase" is "Erase SSD (TRIM + Overwrite)" (it is not an ATA/NVMe sanitize),
  and "Change Serial Number" is "Reformat for New Serial Number". Check File System and Scan File
  Systems run immediately instead of waiting in the Apply queue. The erase dialog no longer shows
  the certification lab's evidence checklist or its Copy button, and the non-Windows metadata
  check says its results come from the last disk scan. A non-Windows file-system repair is no
  longer labeled "Read-only" in the Apply review.

- **R5 Wave 31 local integration passed** - Partition operations now bind reviewed source and raw
  target identities, validate atomic Quick Partition batches against projected layouts, and use a
  locked Restore Image source handle. AI workflow recovery now authenticates and binds snapshots
  to one-use generations, preserves instruction/data roles, and refuses silent context truncation.
  Shared metadata downloads enforce HTTPS, status, size, deadline, and cancellation contracts.
  Complete Release build and all 276 CTests pass. R5 retains explicit recovery-tool, review-ledger,
  naming and app-driven VM certification work; this entry does not claim campaign completion.

- **Removed an unused global analyzer suppression** - Whole-project analysis without
  `unknownMacro` passes with 183/186 active checkers and no findings. The obsolete global exception
  is removed. Remaining exceptions continue under direct-fix review, not permanent grandfathering.

- **Mutation tests cannot wait indefinitely or pass on build errors** - The runner now retains
  per-command logs, bounds child execution, requires actual CTest results, rejects infrastructure
  failures, and verifies the restored build. Panel dialog callbacks close on failed assertions;
  overdue dialog cleanup records a failure. Sixteen runner tests pass, including real timeout and
  child-process cleanup cases, and seven isolated negative drills prove the guards. Unconfirmed
  child termination retains the source snapshot and blocks recovery/build overlap. This addresses
  the Change Cluster Size test that previously waited for manual interaction.

- **R5 review coverage includes previously omitted source languages** - The ledger now enumerates
  the first-party C shim, C/Python/PowerShell tests, and Windows command launchers. New entries start
  pending. Seven classifier tests pass, and five omission cases each fail against the previous
  implementation.

- **Partition preview scaling uses exact bounded arithmetic** - Replaced an unsupported Windows
  clang-analysis division intrinsic with one exact unsigned implementation. Fifteen boundary
  controls and seven focused mutations cover full-width products, carries, quotient bits and
  saturation; all 70 panel cases pass after restoration. No compiler branch or silence was added.

- **AI access policy is one closed typed value** - A single `AiAccessMode` now flows from strict
  combo-box item data through panel snapshots, prompt assembly, tool policy, and Responses request
  validation. Localized/display text and contradictory booleans cannot select policy. Wrong-typed,
  out-of-domain, missing, or invalid values fail closed to no local execution and block payload,
  network, and token-count work. Ten new mutants close three test holes; the three affected
  catalogs now kill all 25 relevant mutants.

- **AI tool errors use one strict schema** - Five duplicate builders in offline, workflow,
  provider, and panel paths now use one `toolError` helper. Every canonical failure has exactly
  boolean `success:false` and a non-empty string `error_message`; nonblank source text is preserved
  and blank text becomes a stable fail-closed diagnostic. True nonduplicates with richer or
  caller-specific envelopes remain separate. The remaining duplicated provider access predicates
  are also unified as enum-owned constexpr helpers. The helper catalog kills 2/2 mutants and
  dead-code analysis confirms one production error-builder definition.

- **Advanced Uninstall controller review converged to zero** - Repeated blob-bound xhigh review
  passes fixed batch admission/cancellation terminals, cleanup lifecycle ordering, deferred report
  totals, stale-worker generations, protected/typed cleanup identity, error-code propagation,
  duplicate/bounded queue admission, auto-clean preference UI, truthful enumeration state, and
  dead or misleading APIs. Distinct leftovers updates no longer masquerade as scan completion.
  Automatic cleanup is deduplicated by full typed identity, preserves generic lifecycle terminals,
  and cannot trigger premature panel refresh. Seven follow-up reviews converged from 10, 9, 5, 4,
  3, 4, and 3 confirmed findings to a final zero-finding pass; one signal-tense lead was refuted by
  live convention and the stale style prose was corrected. A post-naming exact-blob refresh then
  closed two functional leads and five signal parameter names before returning another zero-finding
  pass. All 66 controller cases and 58 separate functional convergence drills pass after
  restoration. Wave 30 closes with all whole-tree hooks green, a clean Release build, and all 273
  CTests passing.

- **Local TruffleHog proof completed without an ignore** - The official v3.97.2 Windows x64 asset
  is cached under ignored `temp/tools`, matched its published SHA-256 before execution, and was
  placed on PATH only for the scan process. Regex/path scan, full-history gitleaks, and TruffleHog
  all report zero findings; the wrapper exits 0, parent PATH is unchanged, and no scanner process
  remains.

- **AI memory and steering are structurally untrusted** - Prompt assembly now returns separate
  trusted instructions and untrusted user context. Workflow/skill catalogs, selected context,
  ConversationStore memory and stored tool output, and queued steering never enter top-level
  Responses instructions. Initial and tool-continuation requests serialize them only as validated
  `user` messages; forged roles and blank structured messages fail before payload creation, token
  counting, or network work. Fifteen prompt/Responses/panel mutants are killed and restored.

- **Profile backup and restore byte progress is live and accessible** - Removed both discarded
  byte-progress silences and the duplicate restore lambda. Backup and restore workers now emit
  initial, throttled, and completed-user byte progress with accurate selected-user totals. A shared
  overflow-safe presentation seam uses bytes when totals are known, user completion when they are
  not, and an indeterminate accessible state when neither total exists. Both wizard pages expose
  accessible names, descriptions, label buddies, real processed-byte completion, and cancellation
  that never fabricates 100 percent. Four old-value/omitted-emission drills are red.

- **Cleanup deletion fallbacks removed and controller state closed** - Permanent leftover removal
  now uses one Windows 10/11 handle-bound seam for files, empty directories, and reparse links. The
  same handle verifies final path and object type before deletion. Legacy disposition, pathname
  file/directory removal, permission retry, and reboot-time pathname scheduling are removed; a
  locked or unverifiable object remains and produces an actionable GUI/headless error. Disposable
  tests preserve junction targets and hard-link peers. The uninstall controller now has terminal
  enumeration/cleanup signals, wired early cancellation, distinct persisted/per-operation cleanup
  policy, checked settings health/sync, validated scan levels, truthful leftover-scan state, queue
  errors, safe enumeration-thread retirement, no dead filter/temp state, and consistent member
  naming. Twenty-three cleanup/controller drills are red and restored. Wave 29 closes with all
  whole-tree hooks green, a clean Release build, and all 273 CTests passing.

- **AI command-guard result cannot bypass approval** - Guard state is private and constructible
  only by evaluation. `allowed()` now means no block and no pending approval; separate accessors
  expose blocked and approval-required decisions without permitting callers to fabricate an
  inconsistent result. The expanded command-guard catalog kills all 20 mutants.

- **AI command guard closed over executable inputs** - Preview and manifest prose can no longer
  alter command authorization. The guard now evaluates the command/program/argument request once,
  scopes registry recursion, binary-content reads, and cached-installer checks to the executable
  clause, and distinguishes quoted data from PowerShell call-operator and interpolated execution.
  Broad HKLM/HKCU recursion is blocked through drive and Registry-provider syntax, including
  accepted `-Rec` through `-Recurse` abbreviations while explicit false remains non-recursive.
  Chocolatey cache approval covers environment, expanded temp, quarantine, cache, and temp paths.
  Four caller-level suites pass, and the new permanent catalog kills all 18 guard mutants.

- **First-party LZFSE shim removed from the vendor warning silence** - The S.A.K.-authored C shim
  now lives under `src/core` and builds as its own object target with `/W4 /WX`; only byte-identical
  upstream LZFSE sources retain `/w`. Build-system lint rejects first-party or unresolved sources
  inside a warning-disabled target. Clang-format, lizard, cppcheck, the pre-commit filters, and the
  whole-project suppression reveal now include first-party `.c` files. A real C fixture prevents
  cppcheck from silently forcing C through C++ mode. Separate drills prove the lint boundary, the
  warnings-as-errors boundary, and real HFS decompression behavior.

- **File Explorer terminal launch fails closed** - Open in Terminal now launches only qualified
  System32 `cmd.exe /D` with the browsed folder as its working directory. The user-writable
  WindowsApps `wt.exe` route and its fallback chain are removed. Every launch result is checked;
  failure is logged and surfaced through accessible status and warning feedback. Fault-injection,
  structural, menu-order, focused GUI, and process-runner tests cover the path. Wave 28 closes with
  all whole-tree hooks green, a clean Release build, and all 273 CTests passing.

- **AI persistence and MCP contracts hardened** - Human-gate persistence now requires an error
  sink, returns generated ids/timestamps to its caller, and carries read warnings into generated
  reports. Mutation leases are process-wide across every manager instance and never time-expire;
  only the exact bearer release or process restart can unblock another mutation. MCP HTTP is
  non-instantiable and self-contained; redundant test-only payload wrappers and the unused model
  default helper are removed. Persistent stdio discovery now validates every tool descriptor,
  follows bounded cursor pagination, reports live server state, keys sub-minimum timeouts by their
  effective value, rejects inherited mutable environments, and refuses empty tool names before
  allocating a pool slot. The legacy one-shot stdio fallback, transport, test, and unsupported-
  platform branches are removed; missing pool wiring fails closed. Separate old-code drills cover
  generated gate state, mandatory non-null error sinks, time-based lease APIs, multi-manager
  overlap, pool validation/keying, malformed discovery, first-page-only discovery, resource/cursor
  limits, null cursors, and stale process liveness.

- **Detached GUI launch failures surfaced** - Advanced Search Explorer-open, File Explorer
  Notepad-edit, Partition Manager BitLocker/Optimize, and Space Analyzer location launches now
  check the existing trusted detached-tool seam. Immediate launch failure produces a plain-text,
  accessible warning and a logged failure; Advanced Search and File Explorer also publish status
  feedback. The process fault injector now covers detached tools, and one structural test pins all
  five GUI guards. Five separate old-code drills turn that test red.

- **Staged VM certification capture batch unified** - File Recovery, destructive ext filesystem
  VM proof, and offline BIOS BCD-break native commands now use the shared ProcessStartInfo seam.
  Existing command records, accepted exit codes, cleanup decisions, destructive identity guards,
  and indefinite waits remain unchanged; process-start failure terminates. Their local launchers
  stage `process_capture.ps1` beside each runner, and File Recovery now hash-verifies both required
  helpers before UAC while pinning `fsutil.exe` to System32. File Recovery no longer retries the
  obsolete fsutil form without the NTFS argument: setup failure terminates, and restore failure is
  recorded as an explicit cleanup error. Three separate capture drills plus the fallback drill
  went red under Windows PowerShell 5.1; the complete contract passes under both PowerShell hosts.

- **Analyzer and review-ledger failures now propagate** - Standalone clang-tidy runs return real
  analyzer/tool failures; the naming health gate opts into a narrowly bounded findings-measurement
  mode while still rejecting non-finding tool exits. Review units now hash filtered local
  working-tree bytes, refresh dirty targets during `next` and `status`, preserve invalidated review
  evidence, reject missing targets, and bind each mark to the exact post-review blob. Clean units
  reuse one batch index inventory while only dirty units are rehashed. Batch reviews also hash the
  exact target before and after Codex, permit unrelated concurrent edits, stop on target mutation
  or any ledger failure, resolve npm PowerShell launchers through the current host, reject
  unsupported command types, and use bounded shared duplex process capture with standard input.
  Clang-tidy analysis now prunes deleted-source entries from a stale compilation database instead
  of failing on a file no longer in the product. Runtime skip audit derives its expected Qt logs
  from CTest JSON registration, ignores stale removed-test logs, and fails if any current log is
  missing.
  Registered PS7/PS5.1 tests pin clean, findings-only, analyzer-failure, ledger-success/failure,
  dirty-target invalidation, same-status-row mutation, missing-target, exact-blob, batch hashing,
  launcher resolution, large duplex pipes, stdin, success, and timeout paths.

- **R5 direct skip tail closed and review ledger advanced** - All 15 remaining directly fixable
  QSKIP sites are replaced by deterministic seams/fixtures. The 25 surviving sites are the proven
  external, privileged, destructive, paid, or live-service interlocks; static inventory is 25
  sites across 10 files and the runtime audit is 5,094 passed functions / 28 reviewed skips (0.55
  percent). Four AI headers gained stored blob-bound briefs and ConversationStore was re-reviewed;
  the live ledger is 1,064 units / 635 pending / 39 self-verifying reviews. Combined Wave 26 gates
  passed: changed-file hooks, healthy naming, full clang-cl coverage build, Release build, and full
  CTest 272/272 in 655.99 seconds.

- **Filesystem and adapter host-state skips removed** - Removed eight QSKIP false greens from
  permission, file-scanner, email-profile, and Ethernet suites. Controlled unprivileged NTFS
  junction/hard-link fixtures now hard-fail when unavailable; file traversal accepts an injected
  canonical resolver; SDDL primary-group coverage uses the real parse/apply-plan collector without
  requiring WRITE_OWNER; and MAC lookup accepts injected adapter identities. Static QSKIP inventory
  falls from 33 sites across 14 files to 25 across 10; the observed audit records 5,094 passed
  functions and 28 reviewed skips (0.55 percent).

- **Next native certification capture batch unified** - OS-migration VBox command and screenshot
  capture, Linux XFS/Btrfs metadata validation, and VM data-media external gates now use the shared
  ProcessStartInfo seam. Existing allowed-failure and accepted-exit-code rules, command records,
  durations, boot polling, screenshot status, output content, and indefinite native waits remain
  explicit; child-start failure terminates. The VM-data launcher stages `process_capture.ps1`
  beside its runner. Four independently selectable old-block drills went red under Windows
  PowerShell 5.1, and the complete registered contract passes under both PowerShell hosts.

- **AI host-state skips replaced with deterministic fixtures** - Read-only installed-program and
  drive actions accept scoped test inventories, ConversationStore exposes an exact manifest-write
  failure hook, and both junction tests now require their unprivileged Windows fixture. Seven
  QSKIP sites are removed while the file-symlink privilege and three live/destructive interlocks
  remain. Static QSKIP inventory falls from 40 sites across 15 files to 33 across 14 files.

- **Automation VM plaintext credentials hardened** - Password staging now creates an empty
  no-share file, applies and verifies an exact current-owner ACL, and only then writes and flushes
  the password. Existing password files must already have the same owner-only DACL and bounded
  non-empty size. Reparse paths and overwrites are refused; failed creation removes only files this
  invocation created, preserves race-planted files, and surfaces cleanup failure. VBoxManage and
  System32 icacls now use reliable cross-PowerShell native exit capture. Registered PS7/PS5.1 tests
  cover positive, ACL/native failure, cleanup, reuse, size, lossless-ASCII refusal,
  overwrite/race, and reparse paths.

- **Native certification capture unified across PowerShell hosts** - File Management live
  certification, Allocate Free Space external proof, and both raw/sanitized BitLocker mutation
  command paths now use the shared ProcessStartInfo capture seam. Standard output, standard error,
  integer exit codes, indefinite-wait behavior, redaction, and caller-specific allowed-exit logic
  remain explicit; process-start failure terminates the gate instead of becoming plausible output.
  The local BitLocker launcher now stages both required helpers with the runner. Registered PS7 and
  Windows PowerShell 5.1 tests pin all three migrations, and each old scoped capture block was
  independently drilled red before replacement. File Management disk auto-discovery also replaces
  its last `SilentlyContinue` with explicit ObjectNotFound classification; every other partition
  enumeration failure terminates with the disk identity and real error.

- **Elevation host-state test skips removed** - Removed nine QSKIP false greens across elevation UX,
  elevation hardening, and mixed-tier operations. Banner creation accepts an authoritative injected
  elevation state, elevation-gate dialog bypass uses a pure preflight, and ownership elevation uses
  a pure refusal seam, so standard and administrator decisions execute on every host. Windows stock
  shield availability is now a hard product requirement instead of a passing skip. Static QSKIP
  inventory falls from 49 sites across 18 files to 40 across 15; the observed audit records 5,092
  passed functions and 30 reviewed skips (0.59 percent).

- **R5 AI plan contracts and review ledger advanced** - AiAppActionPlan validity now requires the
  body that matches its exact powershell/cli/win32_gui method; custom output budgets with
  nonpositive, inverted, over-broker or out-of-range defaults fail closed instead of being silently
  repaired. Six isolated old-code tests went red. Corrected the async runner's reusable-token
  contract and completed stored blob-bound reviews for four AI headers plus three VM-security
  scripts. The live ledger is 1,064 units / 639 pending / 35 self-verifying reviews. Combined Wave
  25 gates passed: changed-file hooks, healthy naming, full clang-cl coverage build, Release build,
  and full CTest 272/272 in 641.28 seconds.

- **Coverage evidence now fails closed** - Line and branch coverage runners delete stale outputs
  before execution, accept output only after successful CTest and coverage-tool exits, reject empty
  reports, require both fresh Cobertura XML and HTML, publish branch reports only after both
  llvm-cov passes succeed, and restore process environment changes. Output is restricted to
  non-reparse descendants of the selected build tree, so cleanup cannot recurse through an
  arbitrary, outside, build-root, or redirected directory. One hermetic fake-tool harness runs
  under PowerShell 7 and Windows PowerShell 5.1 and proves stale output, OpenCppCoverage, child
  CTest, llvm-profdata, llvm-cov report/show, empty/missing output, unsafe-path, and preserved-filter
  behavior.

- **Post-opt-in live-test false greens removed** - Removed 15 QSKIP paths that converted an
  already-requested or already-running external operation into a passing test. Chocolatey bundle,
  Linux ISO network, opted-in UUP dump, and opted-in OpenAI tests now fail on service timeouts,
  API errors, empty results, or missing credentials. Initial paid/live opt-outs remain for all four
  families so default CTest never depends on third-party services. Static QSKIP inventory falls
  from 62 sites across 18 files to 49 across 18; the observed audit records 5,084 passed functions
  and 32 reviewed initial/live interlock skips (0.63 percent).

- **Superseded production audit archived** - Moved the completed June production-grade audit out
  of the live docs bucket after its v0.9.1.9 publication handoff and 263-test status were
  superseded by VERSION 0.9.2.0 and the 272-test suite. Removed it from current Partition Manager
  and Apple filesystem claim-document sets instead of making historical prose a live gate
  dependency. Commercial feature checks now require the same hardware-wipe and queued-operation
  evidence from current certification and changelog owners. A registered structural regression
  rejects restoration of the old live path or either script dependency.

- **Advanced Search default and R5 review fail closed** - SearchConfig now skips file links by
  default, so GUI and other ordinary callers apply QDir::NoSymLinks before a planted UNC target can
  resolve; an exact default test and the production filter-helper test pin both the policy and its
  QDirIterator input. Removed write-only uninstall report/header-label state. Seven header/script
  units gained stored blob-bound review briefs; the live ledger is now 1,062 units / 644 pending /
  28 self-verifying reviews. Combined Wave 24 gates passed: changed-file hooks, healthy naming,
  full clang-cl coverage build, Release build, and full CTest 270/270 in 742.15 seconds.

- **R5 deterministic-fixture, mutation, naming, and action-contract wave** - Removed 20
  deterministic QSKIP sites with generated PST/OST/NST stores, synthetic EXIF/ISO matrices,
  isolated profile/AppData/shortcut fixtures, and hard requirements for bundled UUP and catalog
  resources. The static inventory is now 62 sites across 18 files; the fresh runtime audit records
  5,085 passed functions and 30 reviewed skips (0.59 percent). Added three mutation catalogs with
  15 compile-valid, test-killed mutants; the ratchet is now 49 catalogs / 390 mutants (384 killed,
  six equivalent). Cleared eight more core naming TUs and ratcheted 16 clean units while keeping the
  measured 5,266-finding backlog open. Completed ten blob-bound R5 reviews across action headers and
  metadata tests, removing dead constants/state and correcting public action contracts to shipped
  Windows behavior. The live ledger is 1,061 units / 648 pending / 21 self-verifying reviews.
  Changed-file hooks and the healthy naming gate pass; full clang-cl coverage build exit 0; Release
  build exit 0; full CTest 268/268, zero failures, 724.64 seconds.

- **Avoidable `maybe_unused`/`Q_UNUSED` silences removed and dispatcher health made trustworthy** - Re-audited all 34 `[[maybe_unused]]` attributes and 69 production `Q_UNUSED` sites. Thirty-three avoidable attributes are gone through unnamed callback parameters, exact platform guards, stronger assertions, or explicit live-workload calls; only the environment-gated PST smoke result remains because either a readable detail or fail-closed refusal is valid. Six direct `Q_UNUSED` leftovers are removed through narrower signatures, platform-local declarations, emitted-path use, and dead-parameter/local deletion. The 25 macros that expose six real cross-platform implementation gaps remain open in R5, not accepted. The dispatcher now derives bounded provider health keys only from the canonical operation target, parses object/string gateway envelopes consistently, rejects missing/wrong/contradictory handler success fields, excludes cancellation/invalid/user/policy failures from circuit-breaker poisoning, logs thrown handlers/checkers, keeps operation in missing-handler results, and clears both registration maps through an accurately named API. Seven mutation drills kill each guard removal. A provider-envelope control test also exposed target-dependent bundled-command state; it now uses a deterministic temporary provider fixture in both normal and coverage builds. Changed-file hooks and complete coverage build pass; affected coverage tests pass. Final Release build exit 0; full CTest 267/267, zero failures, 719.17 seconds.

- **Three more coverage warning silences removed and fail-closed AI stores hardened** - Removed `-Wno-missing-field-initializers`, `-Wno-unused-variable`, and `-Wno-unused-function` from the clang-cl coverage tree and forbade their return in build-system lint. The complete fresh rebuild, not the earlier syntax probe, was authoritative: 37 aggregate initializers now state every field, two dead helpers and one separately `[[maybe_unused]]` dead helper are deleted, 35 dead constants are gone, two POSIX-only constants are scoped off Windows, and one ignored KeepAwake result is asserted. The rebuilt compile database contains zero removed flags; full coverage build exit 0 and 21 affected instrumented tests passed. Run-state snapshots now use a required schema, bounded reads/writes, exact I/O errors, and no corrupt-to-default fallback; all nine mutation drills fail when a guard is removed. Skill Markdown now requires strict UTF-8 and frontmatter with explicit identity/description, removes filename/paragraph legacy fallbacks, and passed nine isolated red drills. Subagent tool policy now receives the originating human request, enforces its 1 MiB limit on encoded JSON bytes, and distinguishes parse errors from non-object roots; three mutation drills pass. A full `[[maybe_unused]]` and `Q_UNUSED` necessity audit is recorded in R5: direct cleanups and six supported-path implementation gaps remain open, including non-Windows APFS crypto, POSIX cleanup/raw-device/process-tree handling, MBOX separator validation, and indexed-icon extraction. Changed-file hooks pass. Final Release build exit 0; full CTest 267/267, zero failures, 886.81 seconds.

- **Two more coverage warning silences removed** - Re-enabled `unused-lambda-capture` and `unused-parameter` across the clang-cl coverage tree. The former revealed one unused test capture, which is removed; the latter was stale, with zero findings across 558 first-party and 264 generated TUs. The flags and their CMake commentary are gone, the coverage compile database contains zero removed-flag references, and build-system lint rejects these two flags plus the earlier trigraph silence if reintroduced; a planted flag made the lint gate red and restoration returned it green. Rebuilding every coverage target with `/WX` exposed two unrelated cross-compiler defects that had been hidden by stale objects: an `ActiveConnectionsMonitor` nested-config `{}` default argument rejected in generated MOC and three self-referential `using StubAction::...` declarations. Both are fixed directly with an explicit overload and correct base-class using declarations. The complete coverage build then finished with exit 0, and the three affected instrumented tests passed. Five coverage-only warning flags remain open. Changed-file hooks and two-pass whole-tree cppcheck pass with 183/186 active checks, zero normal findings, and zero stale inline suppressions. Final Release build exit 0; full CTest 267/267, zero failures, 1328.01 seconds.

- **PartitionExecutor broker lifetime made exception-safe** - Re-auditing the last non-tool-limit inline suppression found a real use-after-free path: an exception after publishing a stack `ElevationBroker` skipped both manual clears, destroyed the broker, and left `cancel()` a dangling pointer. The active broker is now shared owned state, conditionally cleared by an unwind-safe scope guard so an older run cannot clear a newer broker; cancellation keeps the existing lock order and broker destruction remains on the execution thread. A private friend-only post-registration hook drives the exact exception window. The new test fails when the scope guard is mutated to a no-op and passes when restored; full Partition Manager core coverage passes. Inline suppressions fell 22 -> 21, and all remaining markers are currently reveal-proven analyzer limitations. Changed-file and two-pass whole-tree cppcheck gates pass with 183/186 active checks, zero normal findings, and zero stale inline suppressions. Final Release build exit 0; full CTest 267/267, zero failures, 1027.78 seconds.

- **Inline suppression tail reduced and changed-header cppcheck repaired** - Removed six more exact `knownConditionTrueFalse` markers by deleting dead boolean plumbing: stale assistant gates now return explicitly, directory traversal returns totals by value, HFS valence/record scans expose their intentional warning/soft-skip contracts as `void`, and APFS relocation preserves blockers without a never-failing bool. Inline cppcheck markers fell 28 -> 22; the STL reveal also fell 295 -> 294. Removing the global `unusedStructMember` suppression exposed a changed-file gate defect: headers were analyzed alone, so live members used from `.cpp` files appeared dead. Header-containing batches now expand to whole first-party source/include/test context, source-only batches stay narrow, and headers outside those roots fail closed. Eleven scope/classifier tests and the actual previously failing pre-commit invocation pass; whole-tree cppcheck reports 183/186 active checks, zero normal findings, and zero stale inline suppressions. The remaining `danglingLifetime` marker was re-audited and exposes a real PartitionExecutor exception-unwind lifetime bug, now tracked for owned-lifetime repair rather than accepted as a tool limit. Final Release build exit 0; full CTest 267/267, zero failures, 902.64 seconds.

- **Suppression direct-fix wave continued** - Removed 20 more `useStlAlgorithm` findings through equivalent standard algorithms across two production files and six test suites, taking the whole-tree backlog from 315 to 295 (236 production, 59 tests). Replaced three individually suppressed raw loops with short-circuit/order-preserving ranges algorithms, reducing inline cppcheck markers from 31 to 28. Removed the coverage-only `-Wno-trigraphs` silence by splitting one RFC 2047 fallback literal into byte-identical adjacent literals and adding an exact Unicode MIME golden test. The clang-cl coverage tree reconfigured and built that test with the warning active; coverage-target CTest passed. Changed-file hooks and the two-pass whole-tree cppcheck gate pass with 183/186 active checkers, zero normal findings, and zero stale inline suppressions. Final Release build exit 0; full CTest 267/267, zero failures, 923.00 seconds.

- **Global `unusedStructMember` suppression removed** - Re-audited the supposedly permanent single-TU limitation by revealing that diagnostic alone. It produced exactly one production finding and zero findings across 252 test sources: `ApfsInPlaceCheckpointResult::ok` was written positionally but never read, while the function's bool return already carries success. Removed the dead field, its initializer value, and the global suppression. Changed-file hooks and the two-pass whole-tree cppcheck gate pass with 183/186 active checkers, zero normal findings, and zero stale inline suppressions. Final Release build exit 0; full CTest 267/267, zero failures, 744.35 seconds.

- **`useStlAlgorithm` direct-fix wave expanded** - Replaced 20 analyzer-identified raw loops with equivalent standard algorithms across 11 production files and one directly related Ethernet test, preserving first-match, early-exit, logging, rollback, and fail-safe behavior. The whole-tree reveal fell from 335 to 315 findings (238 production, 77 tests), with no new suppression or silence. The two-pass cppcheck gate ran with 183/186 checkers, reported zero actionable normal findings, classified exactly 58 Qt slots, and found zero stale inline suppressions. Existing condition and COM-lifetime suppressions touched by this wave were revealed separately and still match their documented constraints. Final Release build exit 0; full CTest 267/267, zero failures, 666.05 seconds.

- **Broad cppcheck test suppressions removed** - Removed `knownConditionTrueFalse:*tests*` after fixing all 12 current findings across six suites. Removed `functionStatic:*tests*` after fixing 4 real helpers and replacing the broad silence with a live-source classifier that recognizes only exact, unique Qt methods declared under `Q_SLOTS`; ambiguity, stale lines, ordinary helpers, non-test paths, missing Python, and classifier failure remain actionable. Seven registered adversarial tests pass, and a real all-files cppcheck run classified the expected 58 Qt callbacks in two batches with zero actionable findings. The `useStlAlgorithm` backlog started down 340 -> 335 through five direct adapter-loop fixes; its global suppression remains until zero. Also moved build-integrated clang-tidy/cppcheck setup before target creation: it previously printed enabled after every target already existed, so it could instrument nothing. Build-system lint now enforces analyzer-before-target ordering. Two-pass whole-project cppcheck passed with 183/186 checkers and zero stale inline suppressions. Final Release build exit 0; full CTest 267/267, zero failures, 898.60 seconds.

- **Failure-silencing PowerShell paths removed** - Storage inventory now carries explicit volume-lookup, BitLocker-state, reliability-query, and per-metric known/error fields; safety blocks mutations whose volume or BitLocker authority is unknown, while UI/headless output reports Unknown/null instead of false/zero. Generated system reports and thermal polling distinguish unsupported, no-data, and query-failed states. Partition Manager cache refreshes, temporary payload/script/staged-image cleanup, VSS cleanup, diskpart volume lookup, SMART queries, and access-path mutations now stop or report failure. Provisioned-package discovery stops on query failure, SFC cleanup is enforced, BitLocker backup records whether label/size metadata is known, and restore-point warnings remain visible while still converting the throttle warning to failure. Production source now has zero error/failure-silencing `SilentlyContinue`, empty-catch, NOLINT, or stderr-null patterns. Its one remaining `SilentlyContinue` suppresses only non-error progress records that would corrupt the inventory's JSON stdout; all command errors remain active. Six combined targeted tests pass. Final Release build exit 0; full CTest 266/266, zero failures, 760.35 seconds.

- **Suppressions and silences re-audited, first direct-fix waves landed** - Added the owner rule that suppressions are last-resort, never grandfathered, and must be re-proven. The clang naming gate previously printed PASS while all 147 translation units failed processing; it now removes only proven driver-only flags from the analysis database, builds generated MOC inputs under the VS developer environment, keeps compiler diagnostics enabled, and rejects processing errors, compiler errors, zero/incomplete TU coverage, and naming findings. Seven PS5.1/PS7 regression cases pass. Two compiler waves cleared 16 unused/dead-constant diagnostics, 3 parse-recovery parameters, all 68 logged/newly-exposed missing aggregate fields, 2 local naming violations, and the nested default-config construction errors without silence. The real non-core gate now passes 150/150 TUs with zero compiler/processing errors and zero naming findings; core's measured 5,271-name style program remains open. All four audited NOLINT sites are gone through direct fixes. Runtime fixes make screenshot evidence deterministic, expose deadline callback failures, stop DHCP capture on query failure, represent dirty-bit query failure as unknown, and fail destructive partition scripts closed on provider/dismount/offline/online/media/ReTrim and same-disk-guard failures while still permitting exact no-volume/no-partition results. Remaining broad suppression classes stay open in R5-IDX-33. Direct-fix wave 1 Release build exit 0 and full CTest 266/266 in 820.46 seconds; non-core clang-health wave 2 Release build exit 0 and full CTest 266/266 in 878.41 seconds.

- **Cppcheck hooks made concurrency-safe** - Full-tree pre-commit execution exposed parallel cppcheck hook batches truncating the same `build/cppcheck_errors.txt`, producing NUL-corrupted output and unexplained failures while hiding actionable findings. The dead-code wrapper had the same defect in its shared generated suppression/findings files and failed with `Stream was not readable`. Both hooks now run serially, all default/generated artifacts are PID-local under the system temp directory, and temporary capture/file-list artifacts are removed after each run. The repaired full-tree hook then exposed and cleared a SearchConfig copy-independence test gap plus an inherited-worker call false-positive through explicit base qualification; serialized all-files cppcheck passes, and the planted-probe dead-code gate passes all 306 source files with zero candidates. Final Release build exit 0; full CTest 265/265, zero failures, 804.48 seconds.

- **Active-document references now fail closed** - Added a pre-commit, CI, and registered CTest gate for tracked top-level `docs/*.md` references. It rejects missing, untracked, case-mismatched, repository-escaping, and incorrectly relative local targets while keeping `docs/future/` parked and allowing active docs to cite archived or future records. Eleven adversarial tests cover both status buckets, fenced/external references, repository-relative code spans, reference definitions, and vacuous scans. The first live run found and fixed one stale AI-plan path. Gate parity is now 44 custom / 8 generic / 44 CI routes; registered CTest count is 265.

- **First safe clang-tidy style slice** - Converted all three positional `Row` aggregate initializers in `optimize_power_settings_action.cpp` to named designated initializers. The exact `modernize-use-designated-initializers` finding count for that file is now zero; formatter, lizard, target build, and target CTest pass. The full-tree cppcheck run also exposed and then cleared two const-correctness findings in the OST/PST integration slots; targeted build and CTest prove Qt MOC invocation still works. The measured whole-tree style program remains open.

- **Completed APFS/HFS driver plan archived** - Moved the fully realized and certified APFS/HFS driver plan into `docs/archive/`, repointed 23 tracked references, repaired archive-relative source/document links, and replaced an ignored build-tree `hfs_format.h` link with the tracked upstream source archive. The live status owner remains `certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json`; the archived plan is its narrative realization record. Future plans remain parked.

- **R5 self-verifying AI review batch resumed** - Ran five pending `src/ai` review units through xhigh Codex with stored blob-bound briefs, independently verified every lead, and fixed 14 confirmed defects in this batch. Package selection no longer authorizes lossy normalized IDs, rewrites unsafe IDs, accepts unbounded queries/metadata, skips malformed later aliases, hides version conflicts, or drops mixed-response rejection counts. Offline downloader run operations now use a process-wide atomic claim. OpenAI model thread-launch failure returns immediately without leaking a worker or impersonating model timeout, and cancellation remains canonical. Chat prompts no longer advertise absent local tools; desktop automation and app-action risk text now match shipped capabilities and access-mode policy; Win32 MCP approvals use a neutral identity. Added one test target and 33-catalog mutation coverage (289 mutants: 282 killed, 7 proven equivalent).

- **Apple capability status made machine-readable** - Added `certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json` as the status owner for 17 HFS+/APFS capability rows and the two physical full-driver track gates. Sixteen rows carry dated certified evidence references; Fusion/Tier2 remains an explicit fail-closed design decision. A new pre-commit and CI gate validates the exact row set, evidence contracts, owner-table mirror, and four release-facing citations. Six registered adversarial tests prove missing rows/evidence, prose drift, missing citations, and a forged Fusion certification all fail. R5-IDX-7 and G21-2 are closed; current gate parity is 44 custom / 8 generic / 44 CI routes.

- **WS3c mutation proofs made permanent** - Added registered mutation catalogs for the genuine-Apple foreign COW allocator and image-resize CLI binding. Real serial rebuild-and-test execution killed all six mutants: relocated generated-ring misclassification, foreign provenance loss, wrong IP queue aging, omitted far-chunk live bitmaps, discarded rebuilt IP free queue, and current-size reuse in `commit-image-resize`. The ratchet now validates 33 catalogs / 289 mutants with 282 killed and 7 proven equivalent; these six have zero survivors.

- **Genuine Apple multi-CIB COW and shrink certified** - Completed APFS follow-ons WS3c and WS3c-2. In-place insert/patch/create-or-replace/delete now adopt a genuine Apple scattered internal pool, allocate CIB/bitmap/CAB/spill copies from its real IP bitmap and two-checkpoint free queue, rebuild that queue, and exclude every authenticated live CAB, CIB, and chunk bitmap. Hermetic genuine-byte fixtures cover the 256 MiB chain and the post-insert 135-chunk/two-CIB state. Host `apfsck -cw` and macOS 26.6 `fsck_apfs -n` passed every xid 4->8 checkpoint before mount and after kernel continuation; kernel read-back matched each operation. The chained foreign result also shrank 18,043,854,848 -> 17,179,869,184 bytes (135 -> 128 chunks, still multi-CIB), with host/Apple fsck and kernel read-back clean. Certification caught and fixed persistent foreign-layout misclassification plus a live far-chunk bitmap collision. The full gate also caught and fixed a generated >1.35 TiB relocated multi-block ring being misrouted into the one-block foreign path. Evidence: `external.apfs-foreign-multicib-cow`.

- **APFS image-resize CLI binding fixed** - `sak_apfs_writer_cli commit-image-resize` parsed `--new-size-bytes` but passed the current `--size-bytes` to the writer, so every image resize became current-to-current and failed. The command and JSON report now use the requested new size. The CLI self-test grows by one APFS block, shrinks back, and requires exact output sizes; mutating the binding back turns that test red.

- **Browser JavaScript complexity debt closed** - Reduced every remaining privileged extension function below the repository's unchanged CCN, parameter and length limits; `scripts/lizard_js_baseline.txt` now has zero debt rows instead of 12. The shipped-worker Node harness grew from 79 to 116 tests and now covers attachment errors, atomic drag/select/media decisions, page-value caps, trustworthy box/screenshot geometry, origin-scoped permissions and HTTP auth, fail-closed occlusion, debugger-event routing, navigation invalidation and one-shot dialog policy. The work also fixed absent drag coordinates becoming `(0,0)`, malformed viewport metrics being reported as a definite out-of-view result, non-finite or silently substituted media values, unbounded full-page capture when device scale/layout was untrustworthy, missing hit-test node ids being treated as unoccluded, and malformed Fetch events throwing without a recorded cause. Every new guard was mutation-drilled separately. The signed extension advanced to 0.3.22 with its pinned id unchanged.

- **Deterministic network-report file test** - Fixed `generateJson_writesValidJsonAndEmitsSignal` comparing a just-written report timestamp against a second independently generated timestamp. The correct implementation failed whenever those calls straddled a one-second boundary; the full Release gate and `ctest --repeat` reproduced it. The test now requires a valid generated timestamp in the written JSON and compares every stable field independently. The previously red repeat passed 100 consecutive runs.

- **Machine-enforced pre-commit to CI gate parity** - Added `scripts/check_gate_parity.ps1` and a registered four-case regression suite. The live audit disproved R5's prose closure: `check_test_registration.ps1` had no CI route, CI's inline tool list was weaker than `check_tool_preflight.ps1` and omitted Node/Git, and eight generic pre-commit hygiene hooks had no CI twin. Build CI now installs pinned pre-commit 4.5.1, runs the same tool preflight and test-registration scripts, executes all eight generic hooks whole-tree through `check_repository_hygiene.ps1`, and runs the parity checker itself. The checker also verifies cppcheck's documented indirect wrapper and full-history gitleaks with `fetch-depth: 0`; tests delete one custom, built-in, and secret-history route in turn and require rejection.

- **Reliable startup performance gate** - Replaced `check_startup_budget.ps1`'s redirected `Start-Process -PassThru` path and shared fixed temp file with the cross-PowerShell `Invoke-CapturedProcess` seam. The gate now drains both streams, records a real integer exit code, terminates timeouts, reports stderr, and cannot collide with a concurrent run. Added a manual pre-commit route and registered `test_startup_budget`: it statically forbids `Start-Process`, requires the shared seam, proves a 1 ms budget turns red, then boots the real Release app under a 30 second control budget.

- **Reverse CI/local parity and portable packaging repair** - Added manual routes for every CI grading script and extended `check_gate_parity.ps1` to enforce both directions (42 custom scripts, 8 generic hooks, 42 CI routes). Local execution then found two real release failures: DbgHelp, a serviced Windows System32 dependency deliberately linked by CrashReporter, was misclassified as a missing redistributable DLL; and `stage_portable_release.ps1` passed child named parameters through array splatting, which binds positionally, so the package path became an invalid vcpkg triplet. DbgHelp is now explicit system policy with a built-app regression; stage helper uses hashtable splatting with a real package-staging regression. Local CI rehearsal now passes stage, archive, clean static smoke, portable startup E2E, release readiness, and full-history gitleaks. CI-matched curated coverage was refreshed to 5,179/7,745 lines (66.87%). Signed-release route resolves current `VERSION` and fails closed until Azure signing.

- **Fresh-clone rehearsal made executable** - `rehearse_ci_locally.ps1 -FreshClone` no longer turns an absent `VCPKG_ROOT` into `/scripts/buildsystems/vcpkg.cmake` and then tries to build an unconfigured tree. It resolves explicit roots authoritatively, otherwise uses environment/existing Qt and vcpkg installs, verifies the toolchain file, and stops before build on clone/configure failure. A registered fast path test proves automatic resolution and invalid explicit-root refusal. The full committed-only scratch clone then configured and built all application/test targets successfully; full-history gitleaks remained clean.

- **R5 dead-source cleanup and enforceable scanner** - Removed 16 owner-approved dead source functions after caller, history and replacement-path adjudication, plus the helper/style constants they alone kept alive. The set covered obsolete APFS pre-COW allocation/checksum helpers, never-wired initial AI timeline/report/workflow utilities, a vCard date formatter no exporter used, an unused filesystem capability factory, and a WiFi header-state getter. `scripts/check_dead_code.ps1` now runs cppcheck `unusedFunction` single-process, self-plants a dead probe so a disabled checker cannot pass, and rejects only source definitions whose exact identifier has no declaration, caller, connect expression or test reference. The hook blocks changed `src/*.cpp`; CI runs all 306 first-party source files. A planted production function turns it red, and the cleaned tree reports zero source candidates. The 17 header-only candidates were then individually checked against live references, backing-state use, tests, feature flows, and introducing history; all were dead and removed. This included a never-populated restore-app wizard cache, while the working page-owned app-install flow remains intact. Exact-reference re-scan reports zero for the full header set.

- **Browser wait-for and JavaScript ratchet hardening** - Extracted `waitForRequest` from the CDP polling shell so exactly-one condition selection and bounded `timeout_ms`/`idle_ms` are pure and tested; `handleWaitFor` is now below the project complexity limit. A second pass found lizard measuring the 21-line `downloadOptions` as 159 lines because its JavaScript tokenizer swallowed seven later top-level functions after a rooted-path regex. The equivalent character checks remove that trigger, and `run_lizard.py` now rejects any JavaScript function span containing another top-level definition so swallowed code cannot pass unmeasured. The pre-commit hook itself was also filtering to C/C++ and printed `Skipped` for `background.js`; it now includes JavaScript in both its type and filename filters, with a structural regression test and an executed-hook proof. The JS baseline shrank 14 -> 12 and the signed extension advanced to 0.3.21 with the pinned id unchanged. Earlier work also fixed two false-green paths: scoped scans never checked for stale baseline rows, and an explicit missing JS path exited 0 after analyzing nothing. Paths are canonical repo-relative keys, scoped runs prune rows for files they actually scanned, and every explicit path must be a real source. The registered Python suite now pins six contracts, the shipped-worker Node suite remains 79/79, and test registration covers `test_*.py` alongside C++, PowerShell and JavaScript.

- **Doc sweep completed: 15 new findings, 18 confirmed, 11 cleared** - The claim sweep that hit the account's weekly limit was finished once it reset: the two batches that never ran (release-readiness, field-notes) plus an independent re-check of all 43 findings that had been reported but never verified. Eleven were CLEARED - the original finder was wrong - which is why the second pass exists; two of those were misidentified line numbers, since the file grew +93 lines mid-sweep and findings had to be re-located by content. Corrected: `PRODUCTION_GRADE_AUDIT` described the gitleaks allowlist as "exact false-positive fingerprints" when entry 4 is an accepted REAL credential that `.gitleaksignore` itself calls "not" a false positive; `RELEASE_READINESS` closed its APFS UI/queue/apply list with "only" while the APFS Container dialog also reaches snapshot create/delete/revert and container resize (certified under A1-A8, so doc rot rather than a policy breach - but a readiness doc understating which destructive operations are UI-reachable is wrong in the direction that matters); three driver-plan rows described dialogs that commit 0ec54a64 removed, though the capabilities remain wired through the operation types, script builder and CLI; the audit named seven APFS writer APIs of which five do not exist, recorded 136/136 CTest against a 254-test suite, and cited metadata block 6 where the runner's default is 199; `RELEASE_READINESS` recorded 142/142 CTest and a 0.9.1.9 package proof against `VERSION` 0.9.2.0; the QA runbook expected the assistant to refuse SUPERAntiSpyware actions its own manifest marks `supported: true`; `APFS_HFS_FULL_DRIVER_WRITE_PLAN` linked two archived docs and anchored the HFS writer to a TU containing zero occurrences of it; and `e2fsprogs/BUILD-NOTES.md` still said ext shrink was blocked pending a certification path that exists and ran. Editing that last file tripped the bundled-tool manifest hash gate - the gate working as designed - so the recorded sha256 was re-derived from the edited bytes.

- **Doc-accuracy gate now checks the remediation tally** - `scripts/check_doc_accuracy.ps1` verified exactly one file (`tests/README.md`). It now also verifies that `docs/CODEX_REVIEW_5_REMEDIATION.md`'s own "N [x] / M [~] / K [ ]" summary line matches the markers actually in that file. That line is the first thing a reader uses to judge how much work is left, and it is hand-carried: on 2026-08-30 it went stale twice in one session - once when an item closed, once when one was reopened - while its date stamp stayed current. Drilled 4/4 red, including the realistic case (a marker flipped without the tally being re-run).
- **Doc-accuracy sweep: measured what the docs asserted, and corrected what the tree contradicted** - Two recorded backlog figures were re-measured and both were wrong. The clang-tidy backlog is 5,624 unique findings across 301 first-party translation units, not the "~995" recorded; the cppcheck suppressions file holds 10 file-level entries, not "26". All 26 inline cppcheck suppressions were re-checked by running cppcheck with inline suppressions disabled: 5 suppress nothing and are removed. Triaging every non-style cppcheck finding (13) and every bug-shaped clang-tidy finding (46) with an adversarial second pass found ZERO real defects - including the flagged "swapped KEK/plaintext-key" in the APFS FileVault wrap path, which is correct. It did find dead code: `FileExplorerTransferEngine::removeReplacedDestination` was declared, defined, documented and never called (it implements the pre-B8-06 replace design), and the `replace_destination` doc comment still described that removed design; both fixed. The parameter-name class (40 cppcheck `funcArgNamesDifferent` + 51 clang-tidy `inconsistent-declaration-parameter-name`, all header camelCase vs definition snake_case) was fixed across 9 headers, taking the whole-project cppcheck count from 84 to 48 - one substantively, since `pst_parser.h` declared `readContentsTable(folder_nid)` while the definition and its only caller both say `contents_nid`.
- **README and docs: corrected claims the code contradicts** - The APFS capability cap is 24 TiB (`kMaximumApfsGeneratedContainerBytes`, and what `apfsCapacityRangeText()` prints), not the 32 TiB asserted in 9 places across 6 docs; 32 TiB is `kApfsInPlaceCommitMaxBytes`, an internal ceiling deliberately set above the certified range and documented as unreachable, and the two lines that name that constant were left alone. README also claimed the OST converter has "8 output formats including IMAP cloud upload" with a supported-formats table listing PST/EML/MSG/MBOX/DBX/HTML/PDF/IMAP, plus PST splitting and XOAUTH2 - none of which exists; the converter produces MBOX only. It claimed MD5 duplicate detection where the worker uses SHA-256 and explicitly rejects MD5, a 142-test badge against 254 registered tests, a 10-tool network suite against 11 registered tabs, and that APFS writes are gated to S.A.K.-generated containers with foreign media fail-closed (the bridge gates on container SIZE and write-enables known-size foreign media). A certification record was citing evidence that says something else: four docs state the APFS physical file proof read `/Fonts/00TT.TTF` at 25056 bytes with SHA-256 `d075a134...`, while the `report.json` they cite records `/.fseventsd/0000000000d34037` at 34163 bytes with SHA-256 `d5b58364...` - - and that file and hash are the HFS+ proof's, recorded against HFS+ in `hfs-read-00tt.json` in the same evidence directory, so an HFS+ read had been attributed to APFS. `/Fonts/00TT.TTF` does exist on the APFS partition (the operator copied files to both Apple partitions) but was never READ there with a recorded hash, and the `/Fonts` export figures appear in no artifact at all. The APFS proof selects its subject by bounded candidate search, so the final run picked `/.fseventsd` instead. Both proofs record Passed, so the certification stands and the figures were unsupported; corrected in all four with the lesson attached. `tools/filesystem/README.md` listed shipped capabilities as blocked six times (APFS write, HFS+ file writes, HFS+ attribute-value writes) - all three ship, and in a file about bundled third-party tools the point is that they needed no third-party tool at all. Also corrected: `CODING_STANDARDS.md` said portable mode is detected by `portable.ini`, which nothing reads (it is a writable `data/` directory beside the exe); `AGENTS.md` said the commit-time secret scan is regex-only, which stopped being true when the `gitleaks-staged` hook was added; `CONTRIBUTING.md` credited the naming gate with catching single-letter variables, which `readability-identifier-length` (disabled) would have done; `browser/README.md` and `register_native_host.ps1` still named a `sak_win32_mcp` target and exe that no longer exist, so the registration script's default path could only ever reach its not-found error.

- **Naming gate: two static regex constants renamed** - `optimize_power_settings_action.cpp` carried `guid_re` and `hex_re`, which the readability-identifier-naming gate requires to be `kGuidRe` / `kHexRe` (the `k` prefix is reserved for constexpr/static/global constants and these are function-local statics). Unrelated to the explorer work; found while running the gates and fixed rather than left.

- **File Management Explorer - closed the last thirteen plan items, six real defects found** - Drove `docs/FILE_MANAGEMENT_EXPLORER_FILES_LIKE_PLAN.md` to zero (7 open + 6 partial -> 0) and archived it. Two items were stale doc rather than open work: the local-file Properties lane was already covered end to end, and progress/cancel had shipped as a full Files StatusCenter clone (per-card byte/item progress, 100ms throttled reporting with derived speeds, cancel token) with four tests. Four GUI lanes were marked "needs a live/local target"; none did, since a QTemporaryDir is a local target and the Add Raw/Image dialog synthesizes a target for any file system, with the APFS range gate driven by the image file's own size. Fixes: a raw target rendered its file system in two different spellings at once (`applyCapabilities` passed the normalized lowercase name to `displayFileSystem`, so the Safety pane and blocker text said "xfs" while the same target's label said "XFS"); a press on empty space in the inactive pane activated nothing, so the next command ran against the other pane's folder, and the pane losing focus kept its selection (Files ShellPanesPage Pane_PointerPressed / Pane_GotFocus); the ExtraLarge Details/List/Columns icon was 48px where upstream `LayoutSizeKindHelper` returns `Constants.ShellIconSizes.Large` = 32, filling the 48px row edge to edge; and sidebar rows carried a second text line that Qt's item view never draws, collapsing into an ellipsis so every badge read as truncated (now single-line per `SidebarStyles.xaml`, with the detail in the tooltip). The visual QA pass also found bad EVIDENCE rather than a bad product: the baseline screenshot captures showed clipped status text the shipped UI never had, because they were grabbed before the first listing landed. New: `scripts/check_files_icon_parity.ps1` re-derives all 26 bundled Files icons from an upstream clone and compares each SVG path to the source XAML `OutlineIconData` (26/26 byte-identical, against a clone HEAD newer than the manifest's recorded commit) - the repeatable script the plan's icon import rules required and lacked. New tests: `previewPaneShowsLocalTextFileContents`, `safetyPaneNamesBlockerForEachRawFileSystem`, `openFolderInSecondPaneListsThatFolderInPaneB`, `commandsActOnTheActivePaneOnly`, `explorerIconsAndShellFollowTheApplicationPalette`, `commandBarIconsAndLabelsAreConsistent`, `statusRowLabelsRenderWithoutClipping`, `sidebarTargetRowsAreSingleLineWithTheDetailInTheTooltip`, `targetKeepsOneSpellingOfItsFileSystem`. Twelve mutation drills, all RED. Screenshot artifacts captured on the native platform (the offscreen plugin ships no fonts, so its captures are unreadable tofu): desktop, narrow, desktop-light, desktop-dark, dual-pane, details-pane, icon-comparison.

- **File Management Explorer functional Files clone - C8 certification (raw + physical + Apple kernel + A/B)** - Certified the finished clone end to end (record: `docs/archive/FILE_EXPLORER_FILES_CLONE_PLAN.md` section 13). Closed the last four parity-audit gaps (create-file command, folder sort placement radios, favorites reorder dialog, sidebar compact rail) with tests. Raw proof: the full explorer transfer matrix ran against foreign `mkapfs` APFS images (`apfsck -cw` EXIT 0 post-mutation) and against an Apple `hdiutil`-created raw HFS+ image that a live Mac then kernel-mounted with `fsck_hfs` "appears to be OK" EXIT 0. Physical destructive proof: a disposable 8TB USB drive's data partition was retyped to the Apple APFS GPT type, a foreign 8 GiB container written to the raw partition device, and the matrix run directly against the `GLOBALROOT` partition path through the production raw-device rule - device readback passed `apfsck -cw` EXIT 0 and the mutated container kernel-mounted on macOS 15.7.7 with `fsck_apfs` EXIT 0 and byte-exact file readback. A screenshot A/B pass against Files 4.1.1 on a virtual monitor (same fixture, same window rect) matched row order and shell anatomy and exposed four real defects that offscreen tests could not catch, all fixed with regressions: an application-wide Ctrl+L log-toggle shortcut made the explorer's Files EditPath binding ambiguous so Qt fired neither (log toggle moved to Ctrl+Shift+L); the adaptive narrow-width collapse never restored the sidebar/info pane on widening; panes started unsorted instead of the Files Name-ascending default; and committing the omnibar path editor with Enter left the editable field active instead of restoring the breadcrumb. Behavior tests also fixed a dead-hotkey defect earlier in the wave (persistent-flyout menu actions shadowing panel shortcuts). Explorer sweep 6/6 green; panel suite 76 tests.
- **File Management Explorer functional Files clone - C4-C7 (context menus, layout fidelity, omnibar modes, status center)** - Continued the Files functional clone (plan: `docs/archive/FILE_EXPLORER_FILES_CLONE_PLAN.md`), every feature derived from the Files source with citations and working identically on mounted local volumes and non-mounted raw APFS/HFS+ targets. **C4 context menus + archives:** background and item context menus rebuilt to the exact `ContentPageContextFlyoutFactory` order (grouped submenus, primary icon row, LOCAL-ONLY and EXCLUDED entries documented), zip Compress ("Create {name}.zip" with the Files selection-naming rule) and all four Extract legs (dialog, here, smart single-root flatten, to-subfolder) with raw targets staged through the certified readers/writers, a Files-anatomy Properties window on Alt+Enter, Remove tags, and Edit in Notepad / Open in terminal (LOCAL-ONLY). **C5 layout fidelity:** the Files per-layout size-kind tables (Details/List/Cards/Grid/Columns row heights and icon sizes with per-layout sliders), group-by with section headers (None/Name/Date Y-M-D/Size/Type/Tags/Path, ascending/descending), the item-checkboxes setting, Columns-blade polish (folder chevrons, blade widths), undo/redo through a storage-history journal (rename/move/copy/create inverse operations; raw deletes stay permanent like Files), Flatten folder, and sidebar drag-pin/reorder dialog/eject plus drag-to-tag. **C6 omnibar modes + settings:** the three-mode omnibar inline (path mode with breadcrumb crumb dropdowns, command-palette mode on Ctrl+Shift+P with fuzzy matching and hotkey chips, search mode on Ctrl+F with live results and recent searches), the toolbar filter header, and the explorer settings surface. **C7 status center (Files StatusCenter clone):** a full card model with the Files two-card lifecycle (in-progress card with live progress swapped for a terminal Success/Failed/Canceled card), discovery ladder ("Discovering items..." / "Discovered N items" / "Processing items..."), 100 ms-sampled byte/item speeds with the collapsed progress bar and expanded speed graph, per-card cancel, the "N of M processed" footer switch per operation family, and the toolbar button with progress ring plus the Files info-badge state matrix; every explorer file operation now runs off the GUI thread - paste copy/move, same-target move, Copy Out/Export, Delete/Recycle, and zip compress/extract all run on workers (a shared transfer engine serves the async worker and the synchronous undo/cross-pane/staging paths; archive cards are indeterminate because the zip codec reports no progress), byte-level progress streams through a bridge transfer observer on local streams and raw reads with whole-file deltas on certified APFS/HFS+ writes (certified engines untouched), a canceled copy removes its partial destination, collisions resolve up front on the GUI thread like the Files pre-operation conflict dialog, undo/redo post their own terminal cards, and the Files "Show the status center" visibility setting (Always / During ongoing operations) landed in the settings dialog. Raw proof: observer byte-delta and cancel assertions run inside the env-gated foreign-`mkapfs` APFS transfer matrix, and the C8 rerun of that matrix left both mutated images `apfsck -cw` EXIT 0 clean.
- **File Management Explorer functional Files clone - C1-C3 (shell, interactions, transfer engine)** - Rebuilt the explorer as a functional clone of files-community/Files derived from the Files source (plan: `docs/archive/FILE_EXPLORER_FILES_CLONE_PLAN.md`), with every file operation working identically on mounted local volumes and non-mounted raw APFS/HFS+ targets through the bridge. **C1 shell:** full-width address row with history flyouts, exact command-toolbar order with New/Selection/Sort/Layout flyouts, in-column status bar counts, tab-actions button + full tab context menu, settings-gated sidebar sections, and an InfoPane-clone details/preview pane (segmented Details|Preview pill, aspect-driven orientation, persisted selected tab). **C2 interactions:** the full Files hotkey map (corrected layout hotkeys, Ctrl+Shift+S dual pane, Ctrl+Space toggle-select, Ctrl+Alt+C quoted paths, Ctrl+= / Ctrl+- zoom, tab/pane accelerators), inline rename everywhere (F2, slow double-click, menu; extension-excluded base-name selection, live restricted-character stripping, reserved-name blocking on local only), the Enter activation matrix (Ctrl+Enter new tabs, Ctrl+Shift+Enter other pane, Alt+Enter properties), mouse4/5 back-forward, middle-click folder to new tab, double-click-empty Up, Ctrl+wheel zoom, and header auto-fit. **C3 transfer engine:** cut with dimmed rows and move-on-paste (same-target moves are real renameEntry reparents through the certified COW writers - directories included; cross-target moves copy then delete only after a whole landing), paste-into-selection (Ctrl+Shift+V), same-folder duplicate with Files incremental naming, the Generate/Replace/Skip conflict dialog with apply-to-all (Replace removes the occupying entry first so raw and local semantics match), recursive folder transfer through new bridge `importDirectoryFromHost`/`deleteDirectoryTree` seams, raw-to-raw transfers staged through a scratch host folder, Delete to the Windows Recycle Bin on local volumes with Shift+Del permanent (raw targets stay permanent-only; shared `sendPathToRecycleBin` helper extracted from CleanupWorker), drag and drop with the Files modifier cascade (Ctrl copy, Shift move, unmodified same-target move / cross copy), 1300 ms spring-open, and lazy drag-out materialization for raw sources, all routed through one per-item transfer kernel. The folder-into-own-subtree guard applies to paste, move, and cross-pane copy. **Raw proof (C3e):** an env-gated bridge test drove every transfer leg against two foreign `mkapfs`-created APFS images - file/dir import, byte-exact export, file and whole-directory COW moves, staged cross-container dir transfer, depth-first raw tree delete - and apfsprogs `apfsck -cw` returned EXIT 0 on both mutated images; the bridge now derives its raw-target opt-in from the engine's own classification (`PartitionApfsWriter::acceptsRawDeviceTargetPath`) so the two can never drift. GUI suites run fully headless (offscreen platform plugin deployed for tests) and this work fixed a real rename bug (editor Return/Escape bubbling into the view activation matrix could open the preview dialog mid-rename).
- **File Management Explorer Files-community UI refactor (R1-R6)** - Rebuilt the explorer shell to the Files-community anatomy after review flagged the old chrome as unlike Files. Layout order is now tab strip on top, a navigation/address row (sidebar toggle, back/forward/up/refresh, breadcrumb address bar, search box, command palette), a subtle icon command bar (labeled New Folder/Write File, icon-only Open/Copy Path/Rename/Delete, right-aligned View + details-pane toggle), a sectioned sidebar with per-row icons and a Scan Disks / Add Raw-Image footer, and a full-width bottom status row (also fixing the previously invisible white-on-light summary text). The address bar is a clickable breadcrumb: one button per path segment with chevron separators, an overflow menu for deep paths, and click-empty-area inline path editing over the same `fileExplorerPathEdit` (Escape or focus loss returns to the breadcrumb). A new explorer-scoped style sheet (`file_explorer_style.cpp`) drives all chrome from `palette()` references so one sheet serves light and dark; a palette-tinting `QIconEngine` recolors every explorer SVG at paint time so icons stay legible in dark mode; and new hand-drawn Fluent-style glyphs (`resources/icons/fluent/`) cover navigation, sidebar rows (home/drive/image/shield/tag/warning), and file rows (folder/file/image via an injected, GUI-free model `IconProvider`). The details view drops grid lines and the vertical header and defaults to the Files-style column set (Name/Type/Size/Modified/Tags) with Created/ID/Attributes/Path opt-in through a new header context menu (persisted). New GUI tests cover the breadcrumb (mirroring, ancestor navigation, overflow, edit-mode swap), search-box Enter prefill, the first-run column set, the icon provider, and an extended shell-region audit.
- **File Management Explorer M7-M12 completion + foreign-media and HFS+ command-route live certification** - Finished the Files-like plan end to end. **Transfers (M9):** clipboard Copy/Paste import of local files into any writable target (typed WRITE confirmation naming the target identity for raw destinations, identity validated immediately before the write), recursive folder copy-out to a local destination (`FileManagementFileSystemBridge::exportDirectoryToHost`, per-file SHA-256, symlink skip, depth/entry bounds), cross-pane Copy to Other Pane (F6) and Compare Panes, and raw-source-to-local copy with a fail-closed read-window size check. **Search (M10):** the search button opens a scoped omnibar search dialog with a target badge, a persisted 20-entry query history, a deduplicated result list, and Clear / Open Result / Open Location routing driven by an `AdvancedSearchWorker` under the current folder. **Detail (M7):** the Properties pane shows file-system-specific storage detail where the reader provides it (APFS Object ID + compressed/sparse flags, HFS+ Catalog ID + resource-fork size), and the Evidence pane links live-certification reports whose target path matches. **Tags/polish (M11):** an in-row Tags column backed by a decoupled provider callback, plus favorites/recent/tags persistence tests. **Foreign-media writes:** the bridge now derives an APFS container's size from its block-0 superblock and write-enables any APFS raw/image target of a known size in the certified engine range - S.A.K.-generated **and** real Apple-created (foreign) media alike - with honest blockers for unknown-size/out-of-range targets; the certified in-place COW engine already handles foreign volumes (macOS-kernel cert commits `8b1ac27`/`efaf07e`/`e851740`). **Live certification (all 2026-07-12, physical + WSL):** foreign-APFS destructive command route on a 7.45 TB real Apple container (create/write/byte-exact read-back/dup-finder/adv-search/delete/read-after-delete/delete-dir all Passed, then Apple-derived `apfsck -cw` EXIT 0 clean); HFS+ destructive command route on a 256 MiB Apple-HFS partition (add rename/read-after-rename, `fsck_hfs` and probe `--hfs-check` Passed before and after); ext4 read-only browse + byte-exact sample read; XFS/Btrfs metadata-only read-only blockers. **Robustness fixes (from independent review):** sidebar rebuilds no longer reset navigation to the target root; dual-pane arrangement now round-trips through the tab session; a stale offline favorite is removable; `copyFileToHost` writes through `QSaveFile` (atomic commit surfaces flush errors, a failed copy never truncates an existing destination) and no longer mislabels an exactly-cap-sized raw source as "capped". New/updated tests: cross-pane and paste enablement matrices, clipboard round trip, folder export, evidence-report matching, Tags column, favorites/recent persistence, and the six review-fix regressions.
## v0.9.2.0 (2026-06-30)

- **Full driver-level APFS + HFS+/HFSX write - Apple-certified (milestones A1-A8, H1-H8, I1, I2)** - S.A.K.'s APFS and HFS+/HFSX write support reached full driver-level parity, each capability proven by Apple's own validators (`fsck_apfs` / `fsck_hfs`) and macOS-kernel mount in the qemu/KVM macOS Sequoia VMs, and the two track gates (A8, H8) proven by physical-USB destructive + crash-interruption + rollback on disposable media (2026-06-28). **APFS (A1-A8):** multi-CIB / CAB space manager to a 24 TiB cap; crash-safe in-place copy-on-write checkpoint mutation of files and directories (create/delete/write/rename/cross-directory move/object-id-preserving byte-range patch); snapshots (create/delete/revert); multi-volume containers; inline zlib `com.apple.decmpfs` compression; credential-gated FileVault encryption (the secret is never persisted and never appears in generated script text); and file clones / sparse files / hard-links / xattr-ACL / in-chunk container resize. **HFS+/HFSX (H1-H8):** streaming catalog, attributes, and extents-overflow B-trees of arbitrary depth/width with split + underflow merge/rebalance; the fragmenting allocator with multi-leaf extents; hard-links, symlinks, and complex/hard-linked delete; inline/broad attribute growth with overflow records; little- and big-endian journal replay; the embedded HFS-wrapper write edge; and decmpfs read+write of all types. **I1 (production wiring):** every certified capability is reachable through the Partition Manager queue -> safety validation -> Apply review -> exact-target identity -> explicit confirmation -> operation report (16/16), with the FileVault secret materialized to an owner-scoped temp credential file at execution and shred-deleted, never on a command line. **I2 (docs/release gate):** `certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json` is the machine-readable status owner and `docs/archive/APFS_HFS_FULL_DRIVER_WRITE_PLAN.md` its narrative realization record; the cross-filesystem plan, File Explorer plan, README, and certification/readiness docs are synced to it, with every claim bounded to its evidence ID. **Fail-closed by design (not defects):** APFS Fusion/Tier2 multi-device is out of scope (no certification rig); encrypted volumes require the user credential; sealed/signed system-volume writes need a typed seal-invalidation confirmation; APFS container shrink and chunk-adding grow are documented follow-ons; arbitrary non-generated Apple-media mutation stays fail-closed at the Apply layer (the COW engine is certified, the production exposure is generated-layout-only); XFS/Btrfs stay read-only metadata. This entry supersedes the earlier in-development "remains blocked" / "64-128 MiB one-spaceman-chunk" / "Apple-native validation pending" notes in the bullets below, which were accurate at the time each was written.
- **File Management cross-filesystem target bridge and explorer** - Added a shared File Management target bridge for mounted volumes, scanned disk/partition inventory targets, and manual raw/image targets. The File Organizer now exposes the selected file-system target and blocks raw/non-native generic moves with explicit safety text; Duplicate Finder can scan supported ext2/ext3/ext4, HFS+/HFSX, and APFS raw/image targets read-only through existing S.A.K. readers; Advanced Search can search supported raw/image targets; and a new File Explorer tab provides target selection, path navigation, directory listing, copy path, text preview, and explicit create folder/write file/rename/delete actions for supported HFS+/HFSX and 64-128 MiB one-spaceman-chunk generated-layout APFS targets. Added the destructive `file_management_live_certifier` lane plus `scripts/run_file_management_live_filesystem_certification.ps1`; the public script now captures native certifier stderr under relaxed native-command error handling so informational worker logs do not false-fail the run. Current live proof covers APFS raw create/write/read/duplicate-search/advanced-search/delete/delete-folder on a JMicron USB enclosure, Disk 2 Partition 2, and HFS+ raw create/write/read/duplicate-search/advanced-search/rename/delete/delete-folder on the Best Buy NS-PCNVMEHDE(-C) USB NVMe enclosure (256 GB), Disk 3 Partition 3.
- **File Management Explorer Files-like foundation** - Added `FileExplorerTargetId`, normalized explorer locations, pane/tab state, view settings, selection summaries, and a UI-independent command registry. Target identity now requires bridge-provided explicit IDs and never derives synthetic IDs. The registry centralizes command text, shortcuts, destructive/write metadata, feature gates for tabs and dual pane, selection requirements, target capability checks, and exact raw write blockers.
- **File Management Explorer shell refactor** - Replaced the target-combo form layout with a Files-inspired shell: grouped sidebar target navigation, command bar, back/forward/up path row, editable path omnibar, model/view details table, bottom status strip, table/sidebar context menus, command shortcuts, and persistent Preview/Properties/Safety/Evidence tabs. Existing open, copy path, preview, create folder, write file, rename, and delete actions remain wired, while button/menu enabled states, status blockers, tooltips, and safety-pane text now use the shared command registry. The shell is now split into dedicated Qt widgets for sidebar, command bar, omnibar, main pane, and details pane so later M5-M12 work can evolve each area without re-growing `FileManagementExplorerPanel`. The sidebar now exposes Home, Favorites, This PC, Mounted Volumes, Disks and Partitions, Raw Images, Recent, and Certification Targets, with persisted favorites/recent/last-target state, target properties, text badges, and stale pane-target write guards. The details table now supports safe multi-select: rename/open/preview/properties stay single-item, while copy path and delete handle multiple selected items. Added `test_file_management_explorer_panel`, `test_file_explorer_item_model`, and expanded `test_file_explorer_types` coverage for shell creation, responsive collapse, sidebar groups, target selection, command blockers, omnibar load, context-menu actions, target-type command states, extended selection, and shortcut smoke coverage.
- **File Management Explorer details view hardening** - Added `FileExplorerSortFilterModel` and `FileExplorerDetailsView` for folder-first proxy sorting/filtering, attributes/capability summary column, persisted column widths/order, loading/empty/error state text, stale async listing result discard, and `QtConcurrent` directory listing so large local/raw target folders do not block the UI thread. GUI coverage now includes pane states, column persistence, and the open route for directory activation.
- **File Management Explorer Files parity correction** - Added a functional command-bar View/layout picker that switches Details/List/Grid/Cards/Adaptive views, exposes a Columns view with current-folder and lazy selected-directory child preview columns, controls item size, hidden items, and file-extension display, and persists view settings per target/path through the new File Explorer settings path only. View modes share one model, one selection model, and one command registry; unsupported future commands such as dual pane and new tab still show product-grade blockers. Search and command buttons execute real current-folder filtering and a registry-backed command palette instead of nonfunctional status-only handlers. The Files-like plan now explicitly moves deeper multi-level Columns polish, tabs/dual pane, and richer search ahead of preview polish so the explorer does not drift into a generic table UI.
- **File Management Explorer Files icon registry** - Added a `FileExplorerIconRegistry` backed by bundled MIT Files Community SVG assets for mapped command, layout, pane, Open, Copy Path, New Folder, Write File, Rename, Delete, Refresh, and dual-pane surfaces. The imported icons are traced to `files-community/Files` commit `8ea6d30` in `resources/icons/files/manifest.json`, registered in `THIRD_PARTY_LICENSES.md`, loaded through `resources/icons.qrc`, and covered by GUI tests that verify registry metadata and non-null toolbar/menu icons.
- **File Management Explorer daily-use completion (M7/M8/M10/M11) + APFS live command-route certification** - Closed the remaining Files-like daily-use gaps: the command palette now groups commands into registry-defined Navigation/File/View/Pane/Target/Safety sections; dual pane gained a stacked (horizontal) split, per-pane view-mode re-application, and an active-pane status summary; explorer tabs persist across app restarts through the new `FileExplorerSessionStore`; the Properties/Safety panes now label an entry's identifier per file system (Object ID / Catalog ID / Inode) and state the real per-file-system reason writes are blocked (`FileManagementFileSystemBridge::identifierLabel`/`safetyNotes`); favorites can be reordered and show an offline row when disconnected, and the recent list has a clear command; app-level item tags ship through `FileExplorerTagStore` (tag/untag, sidebar Tags group, per-folder tag filter) stored only as S.A.K. metadata, never in raw HFS/APFS; and a new Copy Out command (`FileManagementFileSystemBridge::copyFileToHost`) exports a selected file to a local destination with a SHA-256 read-back on a worker thread. Certified on physical hardware: read/browse/sample-read plus Duplicate Finder and Advanced Search passed against two real Apple APFS drives, and both correctly fail closed on writes with the arbitrary-media blocker (2026-07-11); and the full destructive command-route lane (create-directory / write-file / byte-exact read-after-write / delete-file / read-after-delete / delete-directory) passed on a 128 MiB S.A.K.-generated APFS container on a disposable USB flash (2026-07-12, `file_management_live_certifier --destructive`, EXIT 0). New unit/GUI coverage: `test_file_explorer_session_store`, `test_file_explorer_tag_store`, plus registry/panel/model/bridge tests for groups, stacked split, stale favorites, tag filtering, fs-specific labels, and copy-out.
- **Partition Manager APFS generated-layout size guard** - Apple kernel validation in the Sonoma recovery VM rejected the previous 51 GB generated APFS raw target with `spaceman_sanity_check` checkpoint/container corruption even though the Windows-side verifier accepted it. Generated APFS format, repair, File Management writes, and Apply scripts now fail closed outside the certified one-spaceman-chunk 64-128 MiB envelope; the detector now ignores inconsistent APFS spaceman free-space counters when chunk/CIB geometry does not cover the container. Windows destructive APFS raw-format proof now passes on the 128 MiB JMicron slice at `artifacts/file-management-live-certification/disk2-apfs-128mb-raw-format/report.json`; Apple-native validation of that small slice remains pending.
- **Windows raw-device write alignment** - The shared raw-device `QIODevice` now handles unaligned logical writes with aligned read/patch/write cycles and flushes writable raw handles on close, fixing physical HFS+ catalog/data writes that previously failed on `GLOBALROOT` targets with `The parameter is incorrect`.

- **Partition Manager APFS object-type storage-class flags (found by Apple fsck_apfs)** - A macOS Sonoma recovery VM was stood up (VirtualBox, installer-media boot) to run Apple's own filesystem validators against S.A.K.-generated filesystems. `fsck_apfs -n` rejected the generated container with `o_type invalid, o_type 0x1 should be 0x80000001`: generated object headers carried bare type enums without APFS storage-class flag bits, which the Windows-side verifier had accepted. The generated-layout writer now emits proper storage classes - container superblock and space manager ephemeral (`0x80000000`), container/volume object maps and their B-trees physical (`0x40000000`), volume superblock and root file-system tree virtual - and the layout verifier expects the flagged values (the detector already masked flags). Apple's real `fsck_hfs` (hfs-650.0.2) in the same VM fully passed S.A.K.-built HFS+ volumes: catalog, extents overflow, multi-linked files, depth-3 catalog hierarchy, extended attributes, and volume bitmap. Continued fsck_apfs iterations caught and fixed, in order: `nx_next_oid` inside the reserved OID range; the missing checkpoint descriptor area (now blocks 10-17 with a checkpoint map and superblock copy); the missing ephemeral reaper (`nx_xp_data_len`); all dynamic OIDs below the 1024 reserved floor (volume/root-tree/spaceman/reaper now >=1025, physical objects use their block address); and zeroed `nx_ephemeral_info` (now the canonical 0x800040001, byte-verified against a real Apple Sonoma container extracted host-side from BaseSystem.dmg). The generated space manager now carries real internals (chunk geometry, a chunk-info block, and an allocation bitmap). The generated layout was then rebuilt to mirror a same-geometry `newfs_apfs` container position-for-position (two-checkpoint genesis, ghost objects scheduled on real free-queue records, chunk-info/bitmaps inside the internal pool, ghost container omap, empty extent-ref and snapshot-metadata trees, full volume-superblock field set including `nx_next_doc_id` and the unencrypted-volume flag), reaching byte parity with Apple's output everywhere except UUIDs and the root file-system tree. Apple's checker now passes the checkpoint, space manager, free-queue trees, both object maps, the volume superblock, and the snapshot metadata; a guest-written reference file provided the record-level ground truth for the final gate, and the rebuilt record engine closed it: **`fsck_apfs` now reports both the generated volume and the generated container as "appears to be OK", and the macOS kernel auto-mounts the generated volume.** The record engine writes Apple's base entities (tree-root entity with `root`/`private-dir` children), hashed directory-entry keys (CRC-32C over UTF-32LE code points, verified against three Apple-written samples), dstream-id records, full inode values (parent/private ids, timestamps, 0x8000 flags, NAME and DSTREAM extended fields with Apple's exact `xf_used_data` semantics), block-rounded extent lengths, file ids numbered from 16, B-tree info flags/longest-key/value fields, and key ordering by numeric name-hash. A reader order-dependency (extended-field offsets computed in absolute rather than value-relative coordinates) and a directory/file object-id collision in the rewrite path were found and fixed along the way. The remaining cosmetic fsck warning was then root-caused and eliminated: the extent-reference tree now carries a physical-extent record per file (key `paddr | PHYSEXT`, value `{block_count|kind, owning inode, refcount}`), after which `fsck_apfs` reports zero warnings on single- and multi-block files. Arbitrary Apple-media APFS mutation shipped via the new `import-image` flow: any unencrypted, snapshot-free container that the generic reader can walk - including containers written by Apple's own APFS driver - is read file-by-file and re-emitted through the certified writer with optional added/overwritten files; certified in the VM by round-tripping and mutating a kernel-written container with clean `fsck_apfs` verdicts. The HFS+ journal replay was additionally validated against an authentic crash journal: a `newfs_hfs -J` volume written by macOS was hard-reset mid-transaction in the VM, the dirty image captured before remount, S.A.K.'s `replayJournalFromImage` applied the open transaction (1 transaction, 4 blocks, alternate-header sync), and Apple's forced `fsck_hfs -fn` then reported the volume "appears to be OK" with macOS mounting it read-write.
- **Partition Manager HFS+ attribute lifecycle completion** - New `deleteAttributeValue` removes inline and fork-backed extended attributes (releasing allocated blocks and the free-block counter exactly, freeing the attributes B-tree leaf when it empties, and clearing `kHFSHasAttributesMask` on the owning catalog record when the last attribute is removed), and new `createForkAttributeValue` creates fork-backed attributes with fresh block allocations. CLI commands `delete-attribute-image` and `create-fork-attribute-image`; real-volume self-test proof with `fsck_hfs -n -f` after every create/delete step.
- **Partition Manager HFS+ decmpfs LZVN/LZFSE codecs** - decmpfs types 7/8 (LZVN) and 11/12 (LZFSE) now decompress on read and compress on replacement via Apple's reference lzfse/lzvn library vendored at `third_party/lzfse` (BSD 3-Clause, registered in THIRD_PARTY_LICENSES.md), including the bare little-endian offset-table resource-fork container and the LZVN raw-chunk escape. Unknown types keep failing closed.
- **Partition Manager HFS+ three-level catalog trees** - The catalog mutation engine rebuilds index levels generically: depth-3 trees (root index over index nodes over leaves, with per-level sibling links) mutate, split up from depth 2, and collapse back down; the working bound is 256 leaves and 3 levels. A depth-3 unit scenario drives two root splits and a full drain back to one level; the CLI self-test proves depth-3 bulk create (new `create-empty-files-image` command) and delete on a real `newfs_hfs` volume with clean `fsck_hfs` after each phase.
- **Partition Manager HFS+ journal replay** - New `replayJournal` core API and `replay-journal-image` CLI command replay dirty little-endian in-filesystem HFS+ journals: journal-info-block/header/transaction checksum and geometry validation, circular-buffer transaction reads, sector-addressed block writes under the configured write cap, and a verified clean-header commit. Certified by byte-equality against the certified direct-write path plus fail-closed proofs (tampered transaction checksum, non-journaled volume, big-endian journal, out-of-volume targets); `newfs_hfs -J` needs-init journals no-op cleanly.
- **Partition Manager HFS+ two-level catalog engine** - The catalog writer is now a unified tree-mutation engine for one- and two-level catalog B-trees: every catalog mutation (create, delete, allocated delete, folder-tree delete, rename/move) loads the working tree (header map, root index, all leaves; bounded to 64 leaves), applies per-leaf edits with root-index key maintenance, splits overflowing leaves at either depth, removes emptied leaves, collapses two-level trees back to one level when a single leaf remains, and erases freed nodes with exact free-node/map/leaf-count accounting. Depth-3 trees and full root-index splits stay fail-closed. Coverage: a depth-2 unit scenario (third-leaf split, first-leaf index-key updates, cross-leaf rename, folder lifecycle, full drain with collapse), CLI self-test post-split create/rename/delete on a real `newfs_hfs` volume with `fsck_hfs -n -f` after each phase, and physical raw proof with staged depth-2 create/attribute-create/delete plus raw read-back hashes (run 2026-06-10 UTC).
- **Partition Manager HFS+ alternate volume header sync** - Every header-mutating HFS+ operation now copies the primary volume header to the alternate volume header (1024 bytes before end of volume), replacing the prior "alternate volume header was not updated" warning class with a synchronized proof line.
- **Partition Manager HFS+ attribute create** - New `createInlineAttributeValue` core API and `create-inline-attribute-image` CLI command create brand-new inline extended attributes: the attributes B-tree gains empty-tree first-leaf materialization, single-leaf insert, and root-leaf split, and the owning catalog record's `kHFSHasAttributesMask` flag is set so `fsck_hfs` attribute-count buckets stay consistent. Duplicate names, missing catalog IDs, missing attributes forks, and non-opt-in `com.apple.decmpfs` writes fail closed. Real-volume CLI proof materializes the attributes tree on a `newfs_hfs` volume, passes `fsck_hfs`, and verifies the created value hash through the probe certifier; the physical lane proves attribute create on raw USB HFS media.
- **Partition Manager HFS+ B-tree split engine** - `PartitionHfsFileSystemWriter` now performs a catalog B-tree root-leaf split when a create operation no longer fits a one-level catalog: it allocates three free nodes from the catalog header-node map, builds new left/right leaf nodes plus a new root index node as orphan writes, commits with a single header-node write that updates tree depth, root node, first/last leaf, leaf-record count, free-node count, and map bits, then erases the freed old root leaf so `fsck_hfs` accepts the volume. Split preconditions (big keys, variable-length index keys, enough free nodes inside the header-node map, consistent allocation map) fail closed, and catalog mutation on the resulting two-level tree stays blocked with a structured `single leaf node` blocker. Created thread records are now sized to the actual node name instead of a maximum-length record, matching Apple's on-disk layout. Coverage: unit fixtures for empty-file/data-file/folder splits plus fail-closed variants, a CLI self-test sequence on a real `newfs_hfs` volume validated by bundled `fsck_hfs -n -f` after the split, and physical raw-partition proof on pinned expendable USB HFS media.
- **Partition Manager HFS+ extents-overflow growth engine** - Broad allocation growth and bounded file create beyond eight extents now keep the first eight extents in the catalog record and insert overflow records (eight extents per record, keyed by file ID, fork type, and logical start block) into the extents-overflow B-tree, with empty-tree first-leaf materialization, single-leaf insert/remove, root-leaf split, tree free on last-record removal, and freed-node erasure. Allocated-file delete and folder-tree delete remove the deleted forks' overflow records in the same operation. Coverage: unit fixtures for overflow growth/delete and extents root-leaf split, a CLI self-test that fragments a real `newfs_hfs` volume, grows a file into overflow records, passes `fsck_hfs` after growth and after delete, and verifies payload hashes through the probe certifier, plus physical raw proof with raw overflow-file read-back and staged raw overflow-delete on pinned expendable USB HFS media at `artifacts\partition-manager-certification\vm-lab\external-evidence\external.hfs-file-apply-physical\report.json`.
- **Partition Manager HFS+ decmpfs compressed-file round trips** - `readFile` now transparently decompresses `com.apple.decmpfs` type-3 (inline zlib or raw-marker) and type-4 (resource-fork chunked zlib) compressed files with read-cap enforcement, and the new `replaceCompressedFileContent` writer API plus `replace-compressed-image` CLI command rewrite compressed content in the same compression type behind the explicit compressed-file mutation opt-in with decompression read-back proof. Type-4 resource forks are rebuilt with the documented 64 KiB chunk table and resource-map trailer layout. decmpfs types 7/8 (lzvn) and 11/12 (lzfse) fail closed with structured blockers. Compressed replacement is exposed at the core-API and helper-CLI level only (same exposure model as generated-image APFS root-file writes); it is not a Partition Manager panel action until a dedicated UI milestone adds its own queue operation, safety validation, and Apply review. Coverage: unit round trips for both types plus unsupported-type and no-opt-in blockers, and a CLI fail-closed proof against non-compressed targets.
- **Partition Manager APFS snapshot/encryption structural pinning** - The generated-layout verifier used by every generated-layout APFS mutation route now pins snapshot, revert, and encryption state to zero: the volume superblock must carry no snapshot-metadata tree OID, no revert XID/superblock OID, zero snapshots, and zero volume flags, and both the container and volume object maps must carry no snapshot or pending-revert state. Tampered images fail closed with explicit snapshot/revert/encryption blockers. The read-only detector's APFS object-map snapshot field offsets were corrected to the on-disk `omap_phys` layout (`om_tree_oid` 0x30, snapshot tree OID 0x38, most-recent snapshot XID 0x40, pending revert 0x48/0x50), so snapshot-risk gating now reads the real fields. Coverage: unit tamper tests for all five pinned states; large physical raw APFS destructive lane evidence is retained as Windows-side only until rerun inside the 64-128 MiB one-spaceman-chunk envelope and Apple-validated.
- **Partition Manager panel UX** - Disk inventory no longer starts on panel display. The ribbon action starts as **Scan Disks**, changes to **Refresh Disks** after the first scan, and routes disk-count/layout summaries through the main status bar. Sidebar actions now enable only for valid disk, partition, or unallocated selections; Windows-native file-system actions are disabled with clear reasons on non-native HFS+/HFSX/APFS/XFS/Btrfs partitions while Inspect/Browse/Check Non-Windows actions stay available where supported; table and disk-map right-click menus resolve the selected disk, partition, or unallocated target without duplicating ribbon/Pending Operations commands; the disk map highlights a selected whole disk row with the matching layout color; and explicitly painted legend/map colors keep unallocated space dark gray instead of a near-white swatch.
- **Partition Manager inventory and cross-filesystem planning** - Hidden EFI/MSR partitions now get resilient file-system labeling when Windows does not return a mapped volume, inventory lookup tries direct partition, drive-letter, and access-path volume resolution before using protected-partition fallbacks, and missing file-system labels get a small read-only raw signature probe for NTFS, exFAT, FAT12/16/32, ext2/ext3/ext4, XFS, Btrfs, Linux swap, direct or HFS-wrapper HFS+, HFSX, and APFS when raw read access is available. ext2/ext3/ext4 raw detection now parses superblock block size, total/free block counts and bytes, inode counts, group sizing, journal flag, feature flags, and volume label. Linux swap raw detection now parses signature page size, header version, last page, bad-page count, UUID, and label. XFS and Btrfs raw detection parses read-only superblock metadata with sanity notes/warnings, and APFS raw detection parses read-only container metadata with block-geometry sanity notes/warnings. HFS+/HFSX raw detection now parses direct and classic-wrapper volume-header version, journal flag, file/folder counts, block size, and total/free byte counts when the header's block math is valid. Raw detector metadata is persisted into the partition table tooltip and Properties dialog, an Inspect Non-Windows File System sidebar/context action opens a copyable metadata report, a Check Non-Windows File System action opens an original read-only metadata consistency report for XFS/Btrfs/APFS when captured sanity data exists, Check Non-Windows File System also opens an original read-only HFS+/HFSX catalog consistency and attributes B-tree key scan report, and a Browse Non-Windows File System action lists ext2/ext3/ext4, HFS+/HFSX, and APFS directory entries, extracts selected regular files, and exports ext/HFS+/APFS folders recursively through original read-only parser code without mounting or writing source volumes. Added `docs/archive/PARTITION_MANAGER_CROSS_FILESYSTEM_PLAN.md`, `PartitionFileSystemRegistry`, `PartitionExtFileSystemReader`, `PartitionHfsFileSystemReader`, `PartitionApfsFileSystemReader`, `PartitionFileSystemToolManifest`, `PartitionFileSystemToolRunner`, `scripts/check_partition_filesystem_tool_manifest.ps1`, and a CMake-required `tools/filesystem/manifest.json` approval gate for portable Linux/HFS+ detection, read, format, and repair support using original code or bundled open-source tools with no runtime installs. The approved e2fsprogs 1.47.4 bundle now includes `e2fsck`, `mke2fs`, and `resize2fs` under `tools/filesystem/e2fsprogs/`, with upstream source archive, local MinGW patch, notice, build notes, binary hashes, source hash, and companion artifact hashes. ext2/ext3/ext4 now supports read-only check, confirmed format, confirmed repair, confirmed grow, and confirmed shrink through Pending Operations, safety validation, Apply review, elevated PowerShell execution, manifest/hash verification, and explicit confirmation. Linux swap now supports confirmed original SWAPSPACE2 v1 format through Pending Operations, raw target identity, Apply review, generated UUID/label metadata, page-size selection, and explicit confirmation. Non-native write payloads must now target the exact selected `\\?\GLOBALROOT\Device\HarddiskN\PartitionM` raw partition alias; forged, missing, or mismatched target paths are blocked by both safety validation and script generation. The Non-Windows File System check action runs read-only `e2fsck -n -f`, opens original metadata/consistency reports for XFS/Btrfs/APFS/HFS+, or queues confirmed ext repair, sparse-staged HFS repair, and generated-layout APFS checksum repair for Apply. HFS+/HFSX format and repair use bundled hfsprogs through sparse staging after confirmation; APFS browse/extract/export is read-only and follows the APFS checkpoint/object-map path; APFS generated create/format, generated checksum repair, generated-layout root-file write/patch/delete, generated-layout empty root-directory create/delete, generated-layout root-directory child-file write/patch/delete, and generated-layout volume-label change use `sak_apfs_writer_cli.exe` through the same queue/apply safety model, while generated-image root-file create/replace/byte-range patch/delete, generated-image empty root-directory create/delete, generated-image root-directory child-file write/patch/delete, and generated-image volume-label change are helper-exposed with payload/read-back, directory-empty, old/new-label, or negative-read-back hashes. Inline/broad HFS+ attribute growth that requires record expansion, B-tree split, or extents-overflow attribute records, unbounded HFS+ folder-tree delete, complex HFS+ file delete, HFS+ B-tree split/rebalance, broad HFS+ allocation growth beyond the bounded initial-extent slice, recursive extents-overflow-file overflow, deep XFS/Btrfs tool checks, XFS/Btrfs writes, APFS arbitrary Apple-media mutation, non-generated APFS file writes, APFS resize, and APFS encrypted/compressed files remain blocked.
- **Partition Manager ext browser polish** - ext2/ext3/ext4 read-only browsing now displays symlink targets, includes them in copied listings, and exports symlinks as `.symlink.txt` sidecars instead of following or creating links.
- **Partition Manager HFS+ tool support** - Added a source-pinned hfsprogs 540.1.linux3-6+sak-msys bundle under `tools/filesystem/hfsprogs/` with `newfs_hfs`, `fsck_hfs`, runtime DLL notices, Debian source archives, a local portability patch, manifest hashes, license coverage, and image-level validation. HFS+/HFSX format and repair now use sparse staging for raw partition targets, with the same raw-target identity, safety validation, Apply review, manifest/hash verification, operation-report, and explicit-confirmation model as the existing ext tool path.
- **Partition Manager non-native create support** - Create Partition now exposes certified non-native create+format choices for ext2/ext3/ext4, HFS+/HFSX, Linux swap, and generated APFS. These paths create the partition without a Windows drive letter, derive the new `\\?\GLOBALROOT\Device\HarddiskN\PartitionM` alias during Apply, then run the same manifest/hash-validated `mke2fs`, sparse-staged `newfs_hfs`, original SWAPSPACE2 writer, or `sak_apfs_writer_cli.exe` generated APFS formatter used by Format Partition. XFS and Btrfs write/create paths remain blocked.
- **Partition Manager physical HFS+ tool proof lane** - Added `scripts/run_partition_manager_physical_hfsprogs_validation.ps1` and `scripts/launch_partition_manager_physical_hfsprogs_validation_local.ps1`. The launcher uses Windows UAC `runas` auth instead of keypress automation; the elevated runner requires admin, `-Force`, non-boot/non-system disk checks, USB media by default, and serial or friendly-name guards for large disks, then formats sparse staging images as HFS+, HFSX, and HFS+ again by default, repairs/checks them with bundled `fsck_hfs`, copies allocated metadata ranges to the selected raw partition, and verifies S.A.K. raw detection after each case. The 2026-06-06 run passed on expendable USB NVMe disk 2 partition 3 with evidence at `artifacts\partition-manager-certification\vm-lab\external-evidence\external.hfsprogs-physical-destructive\report.json`.
- **Partition Manager HFS+ attribute metadata** - HFS+/HFSX read-only catalog checks now report defined attribute fork and inline metadata, including file ID, logical size, total blocks, extent count, and inline byte counts. Browse Non-Windows File System can extract a selected HFS+ inline or fork-backed attribute value by file ID/name with read caps. The image-only writer helper can replace complete inline attribute values within existing record capacity, replace complete fork-backed attribute values within existing allocated blocks, and grow complete fork-backed attribute values through bounded initial extents with allocation-bitmap/free-block-counter read-back proof; inline/broad attribute growth and compressed-file attribute writes remain blocked.
- **Partition Manager HFS+ writer start** - Added original-code `PartitionHfsFileSystemWriter` support and packaged `sak_hfs_writer_cli.exe` bridge for image-only HFS+ data-fork overwrite/replacement, resource-fork allocated-block replacement, bounded initial-extent data/resource-fork allocation growth, explicit zero-length data/resource-fork truncate, constrained empty-file and empty-folder create/delete, bounded file create with data-fork allocation, allocated-file delete, optional released-block zeroing for file/folder-tree delete, bounded folder-tree delete, inline attribute replacement, fork-backed attribute replacement within existing allocated blocks, and bounded initial-extent fork-backed attribute allocation growth with explicit writer enablement, target confirmation, certification evidence ID, journal override, compressed-file blocking, JSON reports, and read-back SHA-256 verification. Same-size overwrite is covered for initial extents and extents-overflow-backed data files. The helper and core tests now also prove grow/shrink replacement when the new payload fits inside the selected fork's existing allocated blocks, bounded initial-extent data/resource/attribute allocation growth with allocation-bitmap/free-block-counter updates, including catalog or attribute logical-size updates, stale-tail zeroing on shrink/truncate, distinct before/after hashes, data-fork preservation during resource-fork writes, empty-file catalog add/list/read/delete, non-empty file create/read/list/delete, empty-folder catalog add/list/delete, allocated-file delete with secure released-block wipe proof, bounded folder-tree delete with secure released-block wipe proof, fork-backed attribute replacement and growth, and read-back through the probe certifier. Inline attribute replacement is limited to complete inline records and existing record capacity. Fork-backed attribute replacement/growth is limited to complete fork records whose physical extents are allocated, non-overlapping, and inside existing allocation or newly allocated initial extents. New file create is limited to single-leaf catalog inserts and initial data-fork extents. Unbounded HFS+ folder-tree delete, complex HFS+ file delete, B-tree split/rebalance, broad allocation growth beyond the bounded initial-extent slice, recursive extents-overflow-file overflow, inline/broad attribute growth, and compressed-file attribute writes remain blocked pending operation-specific proof.
- **Partition Manager HFS+ catalog rename/move** - Added bounded single-leaf HFS+/HFSX catalog rename/move support to `PartitionHfsFileSystemWriter`, `sak_hfs_writer_cli.exe`, script generation, safety validation, the HFS File dialog, and the physical HFS Apply validation lane. The operation rewrites the source catalog record and matching thread record, updates parent valence when parent records are present, blocks root-folder rename/move, destination collisions, and folder moves into self/descendants, and is covered by core same-parent file rename, cross-parent file move, folder rename, panel queueing, script-builder, safety-validator, and CLI read-back tests. Broad catalog B-tree split/rebalance remains blocked.
- **Partition Manager HFS+ Apply bridge** - Added the `HFS File` partition action for selected HFS+/HFSX raw partitions. The queued Apply script validates the exact selected `GLOBALROOT` partition alias, reads the direct or wrapped HFS volume header, stages only the HFS logical volume span into a sparse image, runs `sak_hfs_writer_cli.exe` for bounded data-fork, resource-fork, bounded initial-extent allocation growth, truncate, empty-file/folder create/delete, bounded file create with data, allocated-file delete with optional released-block zeroing, bounded folder-tree delete with optional released-block zeroing, inline/fork-backed-attribute replacement, or bounded fork-backed-attribute allocation growth, repairs/checks the staged image with bundled `fsck_hfs`, copies changed sparse ranges back, refreshes storage, and keeps unbounded folder-tree delete, complex file delete, B-tree split/rebalance, broad allocation growth beyond the bounded initial-extent slice, inline/broad attribute growth, compressed-file writes, and recursive extents-overflow-file overflow blocked. Journaled HFS+ `fsck_hfs` exit code 8 is tolerated only when the HFS File workflow explicitly allows journaled staging and final raw read-back hashes pass. Physical proof passed on pinned expendable USB HFS media with secure released-block zeroing proof for file/folder-tree delete, final root-listing absence, and evidence at `artifacts\partition-manager-certification\vm-lab\external-evidence\external.hfs-file-apply-physical\report.json`.
- **Partition Manager APFS metadata polish** - APFS raw detection now reports checkpoint descriptor/data bases, next/start indexes, and lengths, space-manager/object-map/reaper OIDs, parsed space-manager main/free block counters with real free-byte reporting when the spaceman object is visible, visible object-map flags/snapshot counts/tree anchors, visible referenced root/non-root B-tree node headers with root `btree_info_t`, populated volume-OID slots from the NXSB container superblock, bounded probe-window APSB volume-superblock candidates with index, name, UUID, role, reserve/quota/allocated block counts, and volume tree OIDs, referenced object headers for known OIDs found in the probe window, plus checkpoint-window sanity warnings. The APFS reader now uses checkpoint/object-map traversal and APFS metadata object-checksum validation for read-only volume browse, selected-file extraction, and bounded recursive directory export. `PartitionApfsWriter` now has fail-closed file/format/repair/resize plans, stricter execution-evidence gates, generated APFS format scratch-image and raw-target formatting, generated-image root-file add/replace/byte-range patch/delete proof with bounded existing root-file preservation, generated-image empty root-directory create/delete proof with empty-listing and absence verification, generated-image root-directory child-file write/patch/delete proof with non-empty directory delete blocking, generated-image volume-label change proof, stale data-block zeroing on delete, payload/read-back, directory-empty, old/new-label, or negative-read-back hashes, generated-image object-checksum repair proof, and generated/minimal raw APFS format/root-file write/patch/delete/empty-root-directory create/delete/root-directory child-file write/patch/delete/volume-label change/object-checksum repair proof. APFS mutation paths enforce a generated/minimal layout guard before mutation and reject malformed generated media or unsupported APFS layouts; generated APFS create/format, generated metadata-checksum repair, generated-layout root-file write/patch/delete, generated-layout empty root-directory create/delete, generated-layout root-directory child-file write/patch/delete, and generated-layout volume-label change are exposed through the queue/apply path, generated-image root-file create/replace/byte-range patch/delete, empty root-directory create/delete, root-directory child-file write/patch/delete, and volume-label change remain exposed through `sak_apfs_writer_cli.exe`, and non-generated APFS file writes, resize, arbitrary Apple APFS mutation, and encrypted/compressed-file reads remain blocked.
- **Partition Manager APFS guard hardening** - The APFS writer helper no longer blanket-enables protected, compressed, snapshot, or multi-volume mutation options. Generated APFS v2 single-volume layouts pass through the generated-layout proof path; active snapshot/revert metadata, unsupported incompatible feature flags, multi-volume containers, non-generated APFS file writes, and arbitrary Apple APFS mutation remain blocked.
- **Partition Manager APFS in-place image format proof** - `PartitionApfsWriter` can now format an existing APFS image target in place after explicit destructive wipe confirmation, clears stale edge signatures, writes the generated NXSB/object-map/APSB/root-tree/spaceman metadata through the same seekable-device block writer that future raw targets will use, and proves post-format APFS detection plus empty-root browse in `test_partition_manager_core`.
- **Partition Manager raw writer plumbing** - Added an explicit read/write raw-device opener for certified writer paths, kept the default parser opener read-only, and split APFS existing-target format into a raw-capable `formatExistingContainerTarget` API with raw-device opt-in plus hardware-evidence preflight and a compatibility `formatExistingImageOnlyContainer` wrapper for image-only callers. Added certifier-only `writeRawRootFile`, `patchRawRootFile`, `deleteRawRootFile`, `createRawRootDirectory`, `deleteRawRootDirectory`, `writeRawRootDirectoryFile`, `deleteRawRootDirectoryFile`, `changeRawVolumeLabel`, and `repairRawObjectChecksums` APIs for generated/minimal APFS raw targets. Added `scripts/run_partition_manager_apfs_raw_format_validation.ps1` and `scripts/launch_partition_manager_apfs_raw_format_validation_local.ps1`; the Windows guarded destructive lane passed on a pinned expendable JMicron APFS GPT partition and proved raw APFS format, generated-layout-gated bounded root-file write, byte-range patch, empty root-directory create/delete, root-directory child-file write/read/patch/delete, checksum repair, volume-label change, root-file delete, and negative read-back. The previous 51 GB evidence is now treated as Windows-side only after Apple kernel validation rejected the large generated spaceman geometry; current Windows-side raw APFS destructive certification passes on a 128 MiB one-spaceman-chunk APFS test partition, and Apple-native validation of that small target remains pending.
- **Partition Manager APFS apply bridge** - Added `sak_apfs_writer_cli.exe` as the production APFS writer bridge packaged beside `sak_utility.exe`. Partition Manager generated APFS create/format, generated-layout checksum repair, and the APFS File write/patch/delete/directory/volume-label action now queue with explicit confirmation, validate the selected raw partition identity, require generated-layout evidence, run through the existing elevated Apply PowerShell path, call the helper, emit JSON operation output, and refresh storage. The helper also exposes generated-image root-file create/replace/byte-range patch/delete plus empty root-directory create/delete, root-directory child-file write/patch/delete, and volume-label change with payload SHA-256, deleted-file SHA-256, read-back, directory-empty, old/new-label, and negative-read-back proof, plus guarded generated/minimal raw root-file, root-directory, root-directory child-file, and volume-label routes that require Windows raw-device targets and hardware evidence. The portable package smoke now requires this helper, `test_sak_apfs_writer_cli` covers image format, generated image volume-label change, generated root-file create/replace/byte-range patch/delete, empty-root-directory create/delete, root-directory child-file write/patch/delete, checksum repair after intentional corruption, and raw-command refusal for normal file paths. Raw helper proof now requires a 64-128 MiB one-spaceman-chunk target for Apple-native certification.
- **Partition Manager APFS child-file patch** - Added generated-layout APFS root-directory child-file byte-range patch support across `PartitionApfsWriter`, `sak_apfs_writer_cli.exe`, safety validation, Apply script generation, and the APFS File dialog. Image and raw helper reports now include child `directory_name`, patch range/hash, read-back hash, and normal-file raw-target refusal coverage; the destructive raw-format validation runner now verifies child write, child patch, non-empty directory-delete blocking, and patched-child delete hash with latest elevated physical evidence recorded.
- **Partition Manager Linux swap and ext VM proof** - Added `scripts/run_partition_manager_linux_swap_vm_gate.ps1`, `scripts/launch_partition_manager_linux_swap_vm_gate_local.ps1`, `scripts/launch_partition_manager_vm_gate_host.ps1`, and `scripts/new_partition_manager_automation_vm.ps1` for raw-disposable-partition SWAPSPACE2 and ext proof inside the VM. The host launcher resolves the real guest password file instead of blank-password guest-control auth, retries Guest Additions desktop readiness before guestcontrol launch, requires direct-admin guestcontrol by default, records redacted auth-preflight failure reports when a VM token is filtered, and keeps keypress UAC acceptance behind explicit `-AllowUacKeypressFallback` only. The dedicated `SAK-PM-Automation-Win11` rerun verified direct-admin guestcontrol, recorded `launch_mode=direct-admin`, `direct_admin_token=true`, and `uac_accept_sent_at=null`, and passed both the Linux swap raw-partition gate and the ext4 format/repair/grow/shrink raw-partition gate without keypress UAC. The Linux swap runner creates a guarded GPT data partition, sets the Linux swap GPT type, writes original SWAPSPACE2 metadata to the raw target, rereads the header, verifies S.A.K. raw detection, and clears the disk back to RAW. `partition_filesystem_probe_certifier.exe` and the original ext/HFS+/APFS browsers now open Windows raw device paths with a shared read-only Win32 `CreateFileW` QIODevice, and 2026-06-05 VM gates passed on disposable VirtualBox disk 1 with evidence at `artifacts\partition-manager-certification\vm-lab\external-evidence\external.linux-swap-format-vm\report.json` and `artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext-filesystem-write\report.json`.
- **Partition Manager physical Apple filesystem proof** - Added `scripts/run_partition_manager_physical_apple_probe_validation.ps1` and a normal-user raw-detection fallback that tries `\\?\GLOBALROOT\Device\HarddiskN\PartitionM` before requesting elevated `\\.\PhysicalDriveN` offset reads. A read-only physical USB NVMe validation passed against an expendable GPT disk with Apple HFS GUID `{48465300-0000-11aa-aa11-00306543ecac}` and Apple APFS GUID `{7c3457ef-0000-11aa-aa11-00306543ecac}`: APFS reported sane container geometry, real free bytes from space-manager counters, root listing, selected-file proof, and bounded recursive export proof from copied user content. The five-partition APFS physical lane now runs bounded recursive file-candidate search and passes selected-file read plus bounded export proof on every APFS partition. Evidence: `artifacts\partition-manager-certification\vm-lab\external-evidence\external.apple-filesystem-physical\report.json` and `artifacts\partition-manager-certification\vm-lab\external-evidence\external.apple-apfs-multipart-physical\report.json`. Unbounded HFS+ folder-tree delete, complex HFS+ file delete, HFS+ B-tree split/rebalance, broad HFS+ allocation growth beyond the bounded initial-extent slice, inline/broad HFS+ attribute growth, compressed-file writes, and arbitrary APFS mutation remain blocked.
- **Partition Manager APFS image-offset proof** - The probe certifier detected a sane APFS container inside `temp\Sonoma 14.dmg` at offset `1233310720` and wrote `artifacts\partition-manager-certification\tool-tests\sonoma-apfs-offset-probe.json`; Tahoe `SharedSupport.dmg` `NXSB` hits remain rejected as direct proof because no 4096-byte-aligned sane APFS superblock was found.
- **Partition Manager physical cross-filesystem destructive proof** - Added `scripts/run_partition_manager_physical_cross_filesystem_destructive_validation.ps1` and `scripts/launch_partition_manager_physical_cross_filesystem_destructive_validation_local.ps1`. The launcher uses Windows UAC `runas` auth, not keypress automation, and the runner requires admin, `-Force`, non-boot/non-system disk checks, USB media by default, and serial or friendly-name guards for large disks. The 2026-06-05 PDT run on expendable USB NVMe disk 2 formatted ext2, ext3, and ext4, ran clean repair/read-only checks, grew and shrank each file system with `resize2fs`, verified S.A.K. raw probes after format/grow/shrink, wrote and verified Linux swap SWAPSPACE2 metadata, detected Linux swap with the probe certifier, and cleared the disk back to RAW. Evidence: `artifacts\partition-manager-certification\vm-lab\external-evidence\external.cross-filesystem-physical-destructive\report.json`.

---

## v0.9.1.9

- **AI assistant production hardening** - Added privacy-preserving OpenAI `safety_identifier` payload support, workflow-selection role preview without a role dropdown, task-specific built-in workflow roles, first-prompt role inference with explicit user role-switch support, automatic first-prompt chat titles that preserve manual rename, persisted Responses API response-chain continuity for reopened chats, result-bubble copy buttons, Enter-to-send/Ctrl+Enter-newline composer behavior, draft new-chat reset behavior, visible background-agent counts, an exact composer-side `Ctx: x/y` context meter backed by OpenAI `/v1/responses/input_tokens`, Codex-inspired workflow/subagent guardrails, per-subagent OpenAI client isolation for read-only parallel workflow delegates, stricter tool-schema payload tests, adversarial prompt-injection smoke coverage, a live Responses API tool-loop smoke, a live input-token endpoint smoke, eight additional common PC repair/cleanup/optimization workflows, and a VirtualBox VM live E2E harness with evidence at `artifacts\ai-assistant-vm-smoke\run-20260604-033445\ai-assistant-vm-smoke-report.json`.
- **Tests** - Added deterministic chat-title generation/redaction, saved assistant response-id restoration, result-bubble copy behavior, session-role persistence, workflow role-diversity checks, exact context-window usage smoke coverage, live Responses API tool-loop coverage, expanded multi-agent workflow evals, and APFS/HFS writer helper self-tests. Current suite: 136 registered CTest tests.
- **Release metadata** - Bumped project/version metadata to 0.9.1.9.

---

## v0.9.1.8

- **Partition Manager panel** - Added the AOMEI/MiniTool-style Partition Manager workspace with ribbon actions, fixed left operation pane, partition table, proportional disk map, pending queue, dry-run/elevated Apply, before/after layout diff, lazy inventory, and storage safety flags. Quick Partition, Extend Partition Wizard, adjacent-donor Allocate Free Space, unallocated Allocate Free Space To, MovePartition start moves, primary/logical conversion, volume serial-number regeneration, one-volume dynamic-to-basic conversion, Data Recovery, Space Analyzer, Disk Benchmark, BitLocker status, HDD defrag, SSD Secure Erase ReTrim/wipe, and Make Bootable Media now have direct queued UI paths where shipped. Destructive metadata/move/dynamic paths require off-volume backup and explicit confirmation before Apply. Disk inventory now loads lazily on first panel display, RAW disks with no partitions stay actionable, portable runtime paths fall back to a writable data root, and the empty app menu bar is no longer created.
- **Partition operations** - Added create/delete/format/drive-letter/label/resize, MovePartition, adjacent donor Allocate Free Space, adjacent unallocated Allocate Free Space To, adjacent merge, split, MBR/GPT conversion with MBR2GPT mode, FAT/FAT32-to-NTFS conversion, clone/image/restore/OS-migration copy plans, copy-partition copy plans, partition recovery, file-system checks, surface tests, hide/unhide, active/inactive, partition type ID changes, initialize/delete-all, boot repair, SSD ReTrim, free-space wipe, partition wipe, clear-level non-system disk wipe, primary/logical conversion, volume serial-number regeneration, and one-volume dynamic-to-basic conversion. MovePartition backs up, deletes, recreates at target offset/size, restores, compares SHA-256 manifests, and repair-scans. Primary/logical and dynamic-to-basic rebuild disk layout through backup/restore. Volume serial regeneration uses backup, reformat, restore, serial change verification, manifest comparison, and repair scan. Legacy Resize payloads carrying hidden start-offset or donor fields are still blocked so only explicit engines can run those workflows.
- **Partition Manager VM smoke** - Added Windows 11 VirtualBox destructive data-disk evidence at `artifacts\partition-manager-certification\vm-lab\partition-vm-admin-report.json`: UAC-elevated admin token, disposable VBOX disk safety guards, GPT NTFS create/format/resize/delete/clear, MBR FAT32-to-NTFS conversion, and final RAW cleanup on two 4 GB non-system disks. This remains supplemental VM data-disk proof; the full strict hardware handoff is now covered by the 12/12 disposable-VHD proof plus the imported 18/18 external VM/hardware/lab evidence matrix.
- **Partition Manager external evidence** - Completed the full matrix-backed external gate set and imported the manifest with 18/18 gates passed. New final evidence covers OS migration target-only boot, UEFI BCD break/repair, BIOS/MBR BCD break/repair, and system MBR-to-GPT conversion in disposable VirtualBox VMs. Evidence lives under `artifacts\partition-manager-certification\vm-lab\external-evidence\`; the imported manifest and paired checklist are `artifacts\partition-manager-certification\vm-lab\external-evidence.imported.json` and `artifacts\partition-manager-certification\vm-lab\external-evidence.imported.checklist.md`. Strict hardware handoff now passes with `HardwareCertified`.
- **Partition Manager MBR2GPT certification** - Completed `external.system-mbr2gpt` in disposable BIOS/MBR VM `SAK-PM-BIOS-MBR-Fixture-20260603-091138`: `mbr2gpt /validate /disk:0 /allowFullOS` and `/convert /disk:0 /allowFullOS` both exited 0, disk 0 changed from MBR to GPT with an EFI System partition, and the converted disk booted under fresh EFI VM `SAK-PM-MBR2GPT-EFI-Boot-20260603-1140` to Guest Additions run level 3 after VirtualBox UEFI boot-file normalization.
- **Startup splash** - Constrained the startup splash window to a fixed 300x300 px size and clarified that the existing progress-complete timer is not a startup delay.
- **Icon polish** - Centralized the Icons8 eye and selector-chevron SVG set so blue password reveal buttons use white eye icons, table reveal buttons keep the normal open/closed eye icons, WiFi search cycle buttons use the same up/down chevrons as selector rollers, Email Inspector/calendar cycle plus fixed-size tab overflow scroll buttons use matching left/right chevrons with reserved scroller width, and Partition Manager ribbon buttons are fixed-size Icons8 SVG controls with disabled SVG mode mappings plus a dedicated Dry Run SVG instead of reusing the surface-test icon.
- **Panel layout polish** - Replaced the Email Inspector select-column header icon with a tri-state select-all checkbox, moved App Installation install/cancel/progress controls into the Install Queue group, removed the extra Installation Actions group, compacted Backup/Restore and Benchmark/Diagnostics quick-tool buttons, reduced shared group-box top padding, restyled the OST Converter form/buttons/filter section to match the shared theme, and moved quick-action status text out of those cards into the main status bar.
- **PST/OST inspector correctness** - Fixed legacy Unicode PST (`wVer=23`) parsing to use 512-byte NDB pages instead of the Unicode4K 4096-byte layout, restored the MS-PST permutative decode table for compressible-encrypted PST data blocks, and removed the BBT/NBT cache cap that hid blocks in large PST archives. Added fixture coverage for both the local PST and OST samples.
- **Email export selection** - Replaced the email-list icon column with checkbox multi-select, moved the save action to `Save Selected Email` beside the preview Images toggle, added export choices for HTML, text, EML, and PDF, and saved per-message attachments alongside HTML/TXT/PDF exports while embedding them in EML.
- **Attachment browser selection** - Added checkbox selection to the all-attachments browser so batch saves no longer depend on Ctrl/Shift row selection.
- **GUI contrast polish** - Kept the existing dark secondary button tone for Backup/Restore wizard card actions, gave missed Settings, Organizer category, Duplicate Finder, Benchmark panel, Application Management, WiFi, migration wizard, ISO/download, settings, log, and dialog buttons explicit shared action styling with hover states, centralized combo/spin/date selector controls behind Icons8 SVG chevrons and calendar icons, lightened shared card surfaces in dark mode, and restored the original Linux ISO Tux icon.
- **Style constants enforcement** - Moved Windows theme QSS, in-app rich text styles, and generated report CSS through shared style/report constants and tightened the raw-style gate so style literals fail outside approved constants.
- **Workflow accuracy** - Pinned TruffleHog secret scanning to the current stable `v3.95.3` tag and refreshed release notes/build-script documentation for the current package contents and readiness gates.
- **Tests** - Added Partition Manager core coverage for inventory parsing, RAW disk initializability, protected-partition blockers, clone/image safety, partition-clone overwrite and capacity checks, recovery write-back acknowledgment/bounds, MBR2GPT scripts, clone verification, create selected-region scripts, resize safety, MovePartition/primary-logical/serial/dynamic-to-basic script generation and validation, adjacent-donor Allocate Free Space, create/format/change-cluster scripts, OS migration boot validation, recovered-partition scripts, merge/resize/label scripts, PowerShell escaping, layout-hash queue guards, and panel chrome. Panel tests cover the fixed sidebar, disk map, context menu, Properties, Data Recovery, Quick Partition, Extend Partition Wizard, adjacent-donor Allocate Free Space, unallocated Allocate Free Space To resize/move queueing, Change Cluster Size, primary/logical, volume serial-number, dynamic-to-basic, Space Analyzer, Disk Benchmark, BitLocker, Disk Defrag, SSD Secure Erase, Make Bootable Media, create-dialog handles, and table/disk-map synchronization. Release gates verify certification matrix integrity, commercial/destructive feature mapping, external checklist/lab package, VHD preflight, strict VHD/hardware orchestrators, certification gap/bundle, feature matrix, release claims, imported evidence reports, and malformed evidence rejection.
- **Release metadata** - Bumped project/version metadata to 0.9.1.8.

---

## v0.9.1.6

- **Dark-mode card polish** - Moved Backup/Restore and Image Flasher card surfaces to shared palette-backed `sakCard` helpers so dark mode no longer keeps local light-only card backgrounds.
- **GitHub Actions Node 24 readiness** - Updated release and secret-scan workflow action majors ahead of GitHub's Node 24 runtime transition.
- **Secret scanning** - Replaced the Node-based Gitleaks action with a pinned, SHA-256-verified Gitleaks CLI install and documented exact historical false-positive fingerprints in `.gitleaksignore`.
- **Release metadata** - Bumped project/version metadata to 0.9.1.6.

---

## v0.9.1.5

- **Dark theme completion** - Fixed local Qt CSS and in-app HTML surfaces so About/Credits content, action cards, AI panes, calendar/search surfaces, transcript bubbles, and email ribbon styling resolve through shared theme constants and palette-aware helpers instead of fixed light colors.
- **Theme infrastructure** - Added light/dark application palettes, repolish on theme changes, and themed HTML browser restyling for existing widgets when the Dark slider changes.
- **Documentation accuracy** - Removed false single-EXE/runtime-dependency/FIPS wording, corrected the local run path, refreshed the latest-version summary, and verified README/About/release descriptions against the current code and bundled tools.
- **Workflow descriptions** - Renamed GitHub workflows and refreshed release-body wording so published releases describe the actual portable ZIP artifact and verification gates.
- **Release metadata** - Bumped project/version metadata to 0.9.1.5.

---

## v0.9.1.4

- **Application vulnerability intelligence** - Added an Application Management > Vulnerability Scanner tab for installed-app and package checks against CISA KEV first, NVD CVE/CVSS details, GitHub Security Advisories, and OSV, with active-exploitation flags, affected products, patch recommendations, published dates, confidence scoring, details, and CSV/JSON export.
- **AI assistant hardening** - Split prompt assembly, provider gateway/tool routing, package/offline/workflow runners, transcript UI, health tracking, trace recording, and policy checks into focused units with explicit error reporting.
- **MCP/provider bundling** - Added portable provider manifests and bundled MCP assets for Win32 app control, Context7 public docs, and Microsoft Docs, with runtime allowlists, availability checks, health/backoff tracking, and release bundle validation.
- **App-control policy** - Added manifest-gated app actions and explicit rules that unsupported app automation fails loudly. Package/app flows now require installed-before-install checks and explicit install intent.
- **Replay, diagnostics, and search** - Added redacted replay traces, provider/tool health diagnostics, capped session search artifacts, and tests for trace redaction, MCP policy, package intent, and tool availability failures.
- **Portable release readiness** - Added clean-extract staging, archive, startup smoke, release readiness, blocking-pattern, third-party license, and portable runtime-state checks. Release documentation now separates unsigned local preflight from signed publication gates.
- **Async and runtime cleanup** - Removed remaining AI-surface blocking wait patterns and hardened broader app process/network execution paths with centralized runner behavior, timeout handling, startup smoke mode, and portable config/log state.
- **Tests** - Current suite: 128 registered CTest tests.

---

## v0.9.1.3

- **AI Assistant Panel v1** - First-tab Codex-style technician workspace with prompt/result chat bubbles, session picker, custom chat names, prompt history, context/instruction chips, workflow details, artifacts button, report generation, and global status-bar integration.
- **Encrypted app-local OpenAI key storage** - User-supplied OpenAI API keys are saved under `<app>/data/credentials/` with Windows DPAPI encryption and owner-only file permissions. No Windows Credential Manager dependency.
- **Local conversation store** - Each session has its own folder under `<app>/data/ai_sessions/` with manifest, transcript, usage, memory, run state, trace data, and session-specific artifacts so context and outputs do not pollute other sessions.
- **OpenAI Responses client** - HTTPS client with selectable model, usage parsing (input, cached input, output, reasoning, total), function-tool calls, web search citations, conversation state via `previous_response_id`, strict-schema local tools, and a versioned SAK user-agent.
- **Local PC action tools** - `run_powershell` with optional SAK elevation, non-admin `run_cmd`, non-admin `run_process`, `take_screenshot`, `download_file`, `sak_package_manager`, and `sak_offline_downloader`. Package/offline requests prefer SAK built-ins before raw shell or web commands.
- **Approval, safety, and cancellation** - Assisted mode shows command approval prompts with full command text; risky/destructive operations can offer restore points; Stop/cancel propagates across model calls, local tools, workflow phases, and subagents.
- **Multi-agent workflow engine** - Main overseer coordinates specialized subagents, shared working memory, phase progress, required inputs, recovery policy, verification, cleanup, artifacts, and human handoff.
- **Workflow library** - Built-in technician workflows for full PC health checks, drive health, Windows Update repair, network repair, BSOD investigation, printer troubleshooting, startup performance, security advisory review, malware/virus removal, PC cleanup, bloatware/adware removal, clean uninstall, app install, offline installer download, offline deployment bundles, tool-assisted tasks, and service reports.
- **Reports and artifacts** - Manual reports can be generated as HTML, Markdown, or plain text to a user-selected location after reportable results exist. Reports evaluate the session transcript, evidence, findings, actions, verification, risks, and remaining recommendations.
- **Redaction** - `CredentialStore::redactSecrets` covers OpenAI keys, bearer tokens, GitHub tokens (`ghp_/gho_/ghu_/ghs_/ghr_`), AWS access keys (`AKIA/ASIA`), Google API keys, Slack tokens, Stripe live/test keys, and `password=`/`secret=`/`token=`/`api_key=` style assignments across model-bound output, JSONL, logs, and reports.
- **Tests** - Added focused AI coverage for token usage, OpenAI response parsing, conversation store, execution broker, cancellation, run state, human gates, recovery policy, package selection, workflow clarification/evals/store, trace store, tool policy/dispatch, subagent runner, and orchestrator behavior. Current suite: 111 registered CTest tests.

---

## v0.9.1.2

- **Email panel performance & stability** - Eliminated GUI freezes and a rescan-mid-loop crash class in the email file scanner by moving its synchronous filesystem traversal off the GUI thread onto `QtConcurrent::run`/`QFutureWatcher`; removed both `QApplication::processEvents()` reentrancy band-aids. Batched row population in the file scanner, attachments browser, and contacts dialog under `setUpdatesEnabled(false)` + `setSortingEnabled(false)` + `QSignalBlocker` to cut per-row repaint cost on large mailboxes. Added a 150 ms debounce timer to the contacts search line-edit and a 50 ms debounce timer to the inspector preview so that CID attachment arrivals and remote-image downloads coalesce into a single `QTextBrowser::setHtml()` call instead of one parse per image. Linked `Qt6::Gui` into `test_pst_parser`, `test_ost_integration`, `test_email_search_worker`, and `test_email_export_worker` to match the parser's `QTextDocument` dependency.
- **Assertion audit (two passes)** - Removed and corrected ~30 misplaced or wrong `Q_ASSERT` calls across core workers and quick actions: tautological status checks immediately after `setStatus()`, asserts on pointers fired before `make_unique` allocation, asserts on optional user-input fields (technician name, ticket number, firewall conflicts), and duplicate `.empty()`/`.isEmpty()` pairs on the same container. Files touched include `config_manager`, `bandwidth_tester`, `wifi_analyzer`, `cpu_benchmark_worker`, `flash_worker`, `email_search_worker`, `email_export_worker`, `ost_conversion_worker`, `user_profile_backup_worker`, `user_profile_restore_worker`, `network_diagnostic_report_generator`, and 7 quick-action implementations.
- **Public-API hardening** - Crash-risk asserts on user-supplied input replaced with `logWarning` + safe-default return in `ConfigManager` getters/setters, `WifiAnalyzer::setScanInterval`, `FlashWorker::setBufferSize`, and `ScreenshotSettingsAction` URI/process-name handling.
- **Optimization** - Extracted duplicated `QStorageInfo` filter loop in `CheckDiskErrorsAction` into a file-local helper with `.reserve()`. Added `qsizetype` loop counter and `log_lines.reserve()` in `BackupBitlockerKeysAction`. Added `[[nodiscard]]` to 8 pure query getters across `app_installation_worker`, `chocolatey_manager`, `detachable_log_window`, `flash_coordinator`, `user_profile_backup_wizard`, and `windows_iso_downloader`.
- **Repo hygiene** - Removed previously-committed `_archived/network_transfer/` (74 files of legacy peer-to-peer transfer code) from version control and added `/_archived/` to `.gitignore`. Added `*.ost` and `cppcheck_errors.txt` ignores.
- **Build quality** - Clean MSVC `/W4 /WX` build, 93 automated tests passing.

## v0.9.1.1

- **Comprehensive documentation accuracy audit** - Verified all documentation, in-app About dialog, GitHub Actions workflow, and third-party license files against the actual codebase. Corrected stale file counts (167 headers, 157 source files, 93 CTest tests across 117 test files), updated Qt modules (added Xml), and refreshed all feature descriptions.
- **OST Converter documented** - Added full OST Converter feature section to README (8 output formats, multi-threaded conversion, deleted item recovery, PST splitting, IMAP upload). Updated About dialog, workflow release body, and plan doc status to reflect implementation.
- **Stale references cleaned** - Removed 7-Zip from About dialog credits and license tab (removed in v0.9.0). Removed scrapped System Tools tab plan from Roadmap. Removed Quick Actions standalone section from release body (panel removed in v0.9.0.6).
- **Missing credits added** - Added iPerf3 (BSD 3-Clause) and Icons8 to About dialog credits. Added iPerf3 full license to THIRD_PARTY_LICENSES.md. Added iPerf3 to README dependencies table and acknowledgments.
- **Workflow hardened** - Added Qt6Xml.dll to required DLL verification. Added iPerf3 presence check to build verification step. Updated release body with current feature descriptions, per-task elevation language, and per-panel settings.
- **Build quality** - Clean MSVC `/W4 /WX` build, 93 automated tests (all passing), 157 source files, 167 headers.

---

## v0.9.1.0

- **Per-task elevation** - Replaced the global `requireAdministrator` manifest with `asInvoker`. The app now runs as a standard user and elevates only for specific tasks that require it, via an elevated helper process communicating over Named Pipes IPC. Tasks drop back to standard privileges once complete.
- **Elevation tier system** - Introduced `ElevationTier` (Standard/Elevated/Mixed) and `FeatureId` enums classifying 40+ features. Consolidated three duplicate `isRunningAsAdmin()` implementations into `ElevationManager::isElevated()`.
- **Elevated helper process** - New `sak_elevated_helper.exe` with `requireAdministrator` manifest, connected via Named Pipes with a custom framed protocol (`[4-byte LE length][1-byte type][UTF-8 JSON]`). Security: random nonce in pipe name, parent PID validation, DACL restrictions, task allowlist, single connection.
- **Elevation broker** - `ElevationBroker` client manages launching the helper, sending task requests, receiving results, and handling cancellation/timeout. Integrated into `QuickActionController` for seamless elevated action execution.
- **Elevation gates** - Reusable `showElevationGate()` dialog prompts users before elevated operations (Image Flasher, UUP ISO, App Installation). Users can restart elevated or decline.
- **Mixed-tier operations** - Backup worker path-access detection (`canReadPath()`), `PermissionManager` `std::expected` overloads, 5 new helper task handlers (TakeOwnership, StripPermissions, SetStandardPermissions, BackupFile, ReadThermalData), `ThermalMonitor::hasCpuTemperature()`.
- **Status bar elevation indicator** - Icons8 Flat Color SVG icons (shield for admin, lock for standard user) with text label and tooltip. "Run as Admin" button to restart elevated when needed.
- **Elevation info banners** - Informational banner on Image Flasher and App Installation panels indicating that some operations may prompt for elevation.
- **Legacy cleanup** - Removed `runElevatedQuickAction()`, `requestAdminElevation()`, CLI argument parsing (`--run-quick-action`), and associated Win32 headers. No more ShellExecuteEx-based self-re-launch.
- **New error codes** - `elevation_required`, `elevation_failed`, `elevation_denied`, `elevation_timeout`, `helper_connection_failed`, `helper_crashed`, `task_not_allowed`.
- **New tests** - 6 new test files with 139 test methods covering elevation tiers, IPC protocol, task dispatcher, mixed-tier operations, UX components, and hardening verification.
- **Comprehensive documentation accuracy audit** - Verified all in-app About panel feature descriptions, wizard welcome pages, README highlights, CHANGELOG entries, and build script claims against the actual codebase. All feature descriptions confirmed accurate. Corrected header file count (142 headers including action headers), corrected README test count reference (74 automated tests).
- **Build quality** - Clean MSVC `/W4 /WX` build, 93 automated tests (all passing), 157 source files, 167 headers.

---

## v0.9.0.9

- **Email inspector HTML/text slider toggle** - Replaced the plain-text/HTML toggle button with a `LogToggleSwitch` slider, repositioned to the bottom row alongside the log toggle for a cleaner layout.
- **Open containing folder in file scanner** - Added "Open Containing Folder" button to the email file scanner dialog, enabling quick navigation to the directory of any discovered mailbox file.
- **Network diagnostics right-click context menus** - Added extensive context menus to all 9 tables (Ping, Traceroute, MTR, DNS, Port Scan, WiFi, Connections, Firewall, Shares) with tab-specific actions (copy IP, traceroute to hop, ping remote, open share in Explorer) and common actions (copy selected/all rows, export CSV, clear).
- **Ping DNS resolution fix** - Added `WSAStartup`/`WSACleanup` to `ConnectivityTester` - `getaddrinfo()` requires Winsock initialization, which was missing. IP-based pings worked but domain name resolution silently failed.
- **SMART report discrepancy fixes** - Updated HTML, JSON, and CSV diagnostic reports to include Serial Number, Interface Type, and NVMe Wear Level columns, matching the data shown in the SMART panel.
- **Documentation audit** - Renamed "Email Tool" to "Email Tools" across all docs (README, About HTML, CHANGELOG, OST Converter plan), corrected Settings section (per-panel settings, not global menu), updated file counts.
- **Build quality** - Clean MSVC `/W4 /WX` build, 74 automated tests (all passing), 138 source files, 135 headers.

---

## v0.9.0.8

- **Offline deployment - Direct Download mode** - Downloads the actual installer binary (EXE/MSI) for each package instead of just the .nupkg wrapper. Supports three package patterns: URL-based downloads (`Install-ChocolateyPackage`), embedded-binary packages (`Install-ChocolateyInstallPackage` with EXE/MSI files inside the nupkg's `tools/` directory), and meta-packages (follows `.install` dependency chain via nuspec parsing). Primary installer selection ensures only the main resource is downloaded per package, avoiding patches and secondary resources. Tested with Office PC preset (10 packages, all succeeding).
- **Install script parser improvements** - Splatting regex now matches any variable name (not just `$packageArgs`) with line-anchored closing brace to handle `${variable}` syntax in URLs. `extractHashtableValue` uses two-pass parsing (quoted first, unquoted fallback). `resolveVariables` handles both `$varName` and `${varName}` references.
- **Quality rules reframed** - Updated the coding-standards doc to position the style rules as best-practice targets rather than hard blockers.
- **Documentation accuracy audit** - Corrected file counts across all documentation (135 headers, 138 source files, 99 test files, 75 CTest tests), updated the CONTRIBUTING.md code-quality section, refreshed tests/README.md structure.
- **Build quality** - Clean MSVC `/W4 /WX` build, 75 automated tests (all passing), 138 source files, 135 headers.

## v0.9.0.7

- **File Converter tab plan** - Comprehensive implementation plan for universal offline file conversion (documents, images, audio, video, spreadsheets, PDFs) with batch processing. New tab planned for the File Management panel.
- **System Tools tab plan** - Comprehensive implementation plan for a centralized launcher of 48+ built-in Windows admin/diagnostic utilities with categorized grid, search, favorites, and availability detection. New tab planned for the Benchmark & Diagnostics panel. *(Later scrapped - plan removed.)*
- **OST Converter tab plan** - Comprehensive implementation plan for multi-threaded bulk OST/PST conversion to PST, EML, MSG, MBOX, and DBX formats with IMAP cloud upload, deleted/corrupt item recovery, metadata preservation, and PST splitting. New tab planned for the Email Tools panel. *(Fully implemented - see OST Converter in Email Tools.)*
- **Documentation accuracy audit** - Corrected header count (134), test file count (96), removed stale Network encryption security claim (feature was removed in v0.9.0.6), updated roadmap with planned features.
- **Build quality** - Clean MSVC `/W4 /WX` build, 74 automated tests (all passing), 137 source files, 134 headers.

## v0.9.0.6

- **Quick Actions panel removed** - Distributed 7 quick actions into their destination panels: Screenshot Settings and BitLocker Key Backup moved to Backup and Restore, Optimize Power Settings / Verify System Files / Check Disk Errors / Generate System Report moved to Benchmark and Diagnostics, Reset Network Settings moved to Network Management. Removed the standalone Quick Actions panel, ActionFactory, and 5 unused actions. All quick actions are now accessible directly from the panel where they are most relevant.
- **Network Transfer panel removed** - Removed the entire Network Transfer feature from the codebase. All source files, tests, and documentation references have been cleaned. Code archived for potential future reuse.
- **Offline deployment enhancement** - Application Management panel now supports offline deployment via exported JSON application lists.
- **Build quality** - Clean MSVC `/W4 /WX` build, 74 automated tests (all passing), 137 source files, 134 headers.

## v0.9.0.5

- **Documentation overhaul** - Complete rewrite of README feature sections to match actual panel organization: Application Management (App Installation + Advanced Uninstall), File Management (File Organizer + Duplicate Finder + Advanced Search), Network Management (Network Diagnostics + Network Adapters + WiFi Manager), Email Tools. Removed stale License Key Scanner references. Fixed Settings section (single Backup tab, not four). Corrected Quick Actions category assignments.
- **In-app About tab rewrite** - About tab HTML updated to reflect all current features: Migration & Backup, Quick Actions, Diagnostics & Benchmarking, File Management, Application Management, Imaging, Network Management, and Email & Data Forensics.
- **Release notes modernization** - GitHub release body rewritten with full per-feature descriptions instead of bullet summaries. Removed stale code signing and installation sections.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing), 186 source files, 151 headers.

## v0.9.0.4

## v0.9.0.3

- **Codebase-wide assertion audit** - Removed ~170+ incorrect assertions left behind by the scrapped assertion-density linter across 22 source files. Eliminated three dangerous patterns: assert-before-create (asserting a member exists at the top of the function that creates it), contradictory assert+guard (asserting non-null then immediately null-checking), and incorrect state assertions (asserting non-empty on legitimately empty data). 1,487 legitimate assertions verified and retained.
- **Error logging completeness** - Added ~15 missing `sak::logWarning`/`sak::logError` calls alongside `QMessageBox` displays across backup wizards, restore wizards, organizer panel, and settings dialogs.
- **Silent error elimination** - Fixed 7 unchecked `QFile::remove()` calls in critical data paths (encryption cleanup, transfer checksum failures, conflict resolution) and 1 unchecked `waitForFinished()` in service removal.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing).

## v0.9.0.2

- **Comprehensive cppcheck cleanup** - Resolved all actionable cppcheck findings across the codebase with `--enable=all --check-level=exhaustive --inconclusive`.
- **Non-ASCII encoding fixes** - Fixed encoding in ~140 source files for clean cross-platform compilation.
- **Static correctness** - Added `static` to 28 functions that don't use member state (`functionStatic`).
- **STL algorithm adoption** - Converted ~43 raw loops to STL algorithms: `std::any_of`, `std::find_if`, `std::for_each`, `std::generate`, `std::accumulate`, `std::count_if`, `std::copy_if`, `std::transform` (`useStlAlgorithm`).
- **Const correctness** - Added `const` qualifier to 6 member functions: `searchMatch`, `trySearchMatch`, `assessSataAttributeHealth`, `assessNvmeHealth`, `groupByHash`, `checkStop` (`functionConst`).
- **Dead code removal** - Removed unused `SmartThreshold::name` field (`unusedStructMember`).
- **Lizard compliance** - All functions meet CCN < 11 and parameter count < 6.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing).

## v0.9.0.1

- **ISO 9660 analyzer** - New `IsoAnalyzer` class parses ISO Primary Volume Descriptors for volume label, publisher, preparer, application, dates, and file count. Automatic Linux distro identification across 74 patterns (Ubuntu, Fedora, Arch, Manjaro, Kali, Pop!_OS, Proxmox, Clonezilla, GParted, Ventoy, FreeBSD, SteamOS, and more) with desktop environment detection. Searches volume label, publisher, preparer, and application metadata fields to maximize detection across different mastering workflows.
- **Tabbed diagnostics panel** - Diagnostic & Benchmark panel restructured into tabbed interface for better organization and navigation.
- **Image flasher ISO info** - Unified ISO information display with size and format rows integrated into the ISO info group box. Info panel always shown when an image is selected.
- **Icons8 SVG icons** - Added 6 new SVG icons (benchmark, duplicate, settings help, source, destination, orchestrator) for improved visual consistency across panels.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing).

## v0.9.0

- **UUP converter rewrite** - Rewrote `UupIsoBuilder` to drive the bundled `UUPMediaConverter.exe` directly via QProcess, replacing the ConvertConfig.ini generation and batch-script pipeline introduced in v0.6.2. Removed 7-Zip dependency, retry/fallback logic, and broken cancel path. Added `classifyConverterFailure()` for structured error diagnostics and converter output analysis.
- **Code quality audit** - Assertion-density audit, function length / complexity refactoring, magic number extraction, nesting depth reduction across the codebase.
- **Updated licenses & credits** - THIRD_PARTY_LICENSES.md, README acknowledgments, and about dialog updated to reference UUPMediaCreator/OSTooling and bundled wimlib/libwim.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing).

## v0.8.8

- **Error handling hardening** - Clarified best-effort banner probe in port scanner.
- **Magic number elimination** - Extracted `kTimeoutThreadShutdownMs`, `kTimeoutThreadTerminateMs`, `kTimeoutWorkerResetMs` for worker lifecycle, and `kFlashBufferSize`, `kVerifySampleMax`, `kVerifyBlockSize` for flash operations. All bare numeric literals replaced with named constants.
- **Build quality** - Clean MSVC `/W4 /WX` build, 91 automated tests (all passing).

## v0.8.5

- **Enterprise-grade Directory Organizer** - Merged duplicate finder into the organizer panel. Added confirmation dialogs before destructive operations (file count + collision strategy warning), category validation (empty mapping / duplicate name detection), Reset to Defaults button, cross-operation locking (disables organizer widgets during dedup and vice versa), duplicate directory prevention, and scrollable results dialogs for large output.
- **Parallel duplicate hashing** - Dedup settings now expose parallel hashing toggle and thread count spinner with auto-detected ideal thread count display.
- **Codebase security hardening** - 20+ files fixed: `findChild` null checks, hardcoded paths replaced with environment variables (`%SystemRoot%`, `%ProgramFiles(x86)%`), `QProcess::waitForStarted` timeout checks, insecure temp files migrated to `QTemporaryFile`, thread-safe `setError()` in USB creator (29 assignments migrated), `SetFilePointer` -> `SetFilePointerEx` for large-disk correctness.
- **UI robustness** - `setFixedSize` -> `setMinimumSize` across 3 dialogs for DPI scaling, centralized style constants (`style_constants.h`), tooltip event filter parent fix.
- **Build quality** - Clean MSVC `/W4 /WX` build, 76 automated tests (all passing).

## v0.8.1

- **Network Diagnostics UI polish** - Horizontal 4-column adapter detail layout (Identity, Addressing, Gateway/DNS, Status) replaces single stacked label for better space utilization. Tightened adapter section margins to maximize table visibility. Removed unused report generation section from the Network Diagnostics panel (reports remain in PC Diagnostics). Speed column widened, adapter detail area compacted, QSplitter layout for adapters/tools split.
- **UI refinements** - Style constants centralized (`style_constants.h`), keyboard shortcut improvements, accessible names audit, and layout fixes across multiple panels.

## v0.8.0

- **Advanced Uninstall panel** - Deep application removal with leftover scanning and cleanup. Enumerates Win32, UWP, and provisioned apps. Three uninstall modes: standard, forced (registry-only), and batch queue. Post-uninstall leftover scanner detects orphaned files, folders, registry keys, services, scheduled tasks, firewall rules, startup entries, and shell extensions across three depth levels (Safe / Moderate / Advanced). Risk-level color coding per item. Settings modal with recycle bin deletion, auto restore point, default scan level, and select-all preferences. Locked files are automatically scheduled for removal on reboot via `MoveFileExW`. Registry snapshot engine captures before/after diffs.
- **Network Diagnostics panel** - 10-tool network diagnostic suite: Ping, Traceroute, MTR, DNS Lookup, Port Scanner, Bandwidth (iPerf3 + HTTP), WiFi Analyzer, Active Connections, Firewall Auditor, and Network Share Browser. Adapter inspector with full IPv4/IPv6 config, DHCP, driver details, and traffic stats. Ethernet settings backup/restore to JSON for cross-machine portability. HTML and JSON report generation with technician metadata.
- **76 automated tests** - Full coverage including Advanced Uninstall (types, controller, leftover scanner, registry snapshot engine) and Network Diagnostics (types, utils, report generation).

## v0.7.0

- **Advanced Search panel** - Enterprise-grade grep-style file content search with a three-panel interface (file explorer, results tree, preview pane). Supports text, regex, image metadata (EXIF/GPS), file metadata (PDF/Office/audio/video), archive content (ZIP/EPUB with deflate decompression), and binary/hex search modes. Includes a regex pattern library with 8 built-in patterns and custom user-defined patterns with JSON persistence.
- **Modernized About panel** - Rebuilt as a multi-tab view (About, License, Credits, System) with styled HTML, full dependency attribution (12 third-party components), and live runtime info. Removed dead `AboutDialog` class.
- **Unified UI polish** - Glass-effect 3-stop rgba button gradients, transparent widget backgrounds eliminating patchy gray/white artifacts, harmonized margins and border-radii via style tokens, centered quick-action labels, consistent UUP progress bar height.
- **Code quality discipline (ongoing)** - Code quality tooling (Lizard complexity, cppcheck) and a compliance plan are in place. Current status is tracked and addressed as part of the enterprise hardening work.

## v0.6.3

- **Code cleanup** - Removed legacy `BackupWorker`, `BackupWizard`, and `RestoreWizard` classes that had been superseded by the user-profile wizard suite.
- **Renamed panels for clarity** - `BackupPanel` -> `UserMigrationPanel` (`user_migration_panel.h/.cpp`); `WifiQrPanel` -> `WifiManagerPanel` (`wifi_manager_panel.h/.cpp`). All internal member names and CMake source lists updated.
- **Dead code pruned** - Removed unused member variables and stale includes from `browser_profile_backup_action.h` left over from a previous refactor.
- **Accurate tech-stack docs** - `THIRD_PARTY_LICENSES.md` now includes the bundled `qrcodegen` library (MIT, Project Nayuki) and corrects the Qt module list. Backup Known Networks action added, WiFi Manager feature section added.

## v0.6.2

- **Replaced UUP converter** - Switched from `uup-converter-wimlib` batch scripts to a patched build of [UUPMediaCreator](https://github.com/OSTooling/UUPMediaCreator) (OSTooling). AppX provisioning is fully skipped to avoid DISM servicing-stack failures on Professional editions. The converter is bundled as a self-contained .NET 8 executable.
- **License compliance** - Added complete license notices for all bundled tools (aria2, UUPMediaCreator, wimlib/libwim, 7-Zip, ManagedDism, Microsoft ADK utilities) to THIRD_PARTY_LICENSES.md and README acknowledgments.
- **New integration tests** - Verifying the converter executable is present, launches without forking, shows help output, and exits cleanly on missing UUP files.

## v0.6.1

- **Fixed Windows ISO downloads** - Microsoft's UUP CDN serves HTTP-only URLs; the strict HTTPS-only validation was rejecting every download file. HTTP is now allowed for `*.microsoft.com` origins (files are SHA-1 integrity-verified).
- **Fixed Linux ISO downloads** - Added proper User-Agent headers to aria2c and HTTP requests to resolve 403 errors from SourceForge/CDN mirrors. Updated SystemRescue and Clonezilla download URLs.
- **Bundled aria2c** - aria2c 1.37.0 is now included in local builds and CI so ISO downloads work out of the box.
- **Expanded test suite** - Tests covering diagnostics, security, and ISO download pipelines.
