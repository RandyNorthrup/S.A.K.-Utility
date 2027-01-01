# APFS live re-cert follow-on program

Origin: the 2026-08-10 live re-certification of the R5 APFS-writer residual campaign
(waves A-G) against GENUINE Apple containers on the macOS VM (10.10.11.102, macOS 26.6,
apfs_kext 2811.160.7). That re-cert is recorded in docs/archive/CODEX_REVIEW_5_REMEDIATION.md
("Fix wave 3 -> LIVE RE-CERT DONE") and the campaign scratchpad apfs_deferred_residuals.md.

Verdict of the re-cert: no wave A-G fail-closed guard false-rejects genuine Apple metadata
on any supported path. It certified clean (kernel mount + read-back sha-match + fsck_apfs
"container appears to be OK"): list-image walk, import-image + add, in-place COW
patch/insert/write/delete (single-chunk), resize shrink (F51 zone), and (after the fix
below) resize grow. It also surfaced the concrete work items tracked here. Randy
(2026-08-10): "all of this needs to be done" -- every item below is REQUIRED, not optional.

Chosen order: (1) broaden the live cert first (it is 2-for-2 at finding real defects and
may reshape the fixes), (2) import metadata fidelity, (3) foreign multi-chunk in-place COW,
(4) infra backlog last (needs no live rig; everything else uses the VM while it is up).

--------------------------------------------------------------------------------
## DONE

- [x] GROW chunk-0 free-count off-by-reclaimed (commit ea3ee59, doc 6521c5d).
      A real multi-chunk-source grow frees aged main-free-queue runs into chunk 0's
      bitmap but layoutMultiChunkGrow seeded chunk 0's cib free count from the SOURCE
      count, under-counting by reclaimed.size(). Pre-existing (2026-07-03), invisible to
      the generated gate. Fixed by recomputing chunk 0 free from the bitmap popcount.
      Re-certified on a real Apple container (fsck_apfs OK pre-mount; apfsck clean
      256->512 and 256->1024); Release ctest 225/225.

- [x] RAW-DEVICE grow certified on PHYSICAL hardware (2026-08-10, PhysicalDrive3,
      28.9GB disposable USB, elevated). commitRawResize is a distinct entry point from
      the image cert: openRawInPlaceCommitTarget + deviceAlreadySized=true +
      flushCommitTargetThenClose over sector I/O, none of it exercised by
      commitImageOnlyResize. Certified end to end: raw-copied a generated 256MiB
      (2-chunk) container to device offset 0 with a zeroed tail to 512MiB, then
      commit-raw-resize grew it in place 256->512MiB (4 chunks) directly on
      \\.\PhysicalDrive3 (ok, blockers=[], xid 2->3), read the grown 512MiB back off
      the raw device, and verified: apfsck -cw clean AND Apple-kernel fsck_apfs -n
      ("The container /dev/rdisk4 appears to be OK", checkpoint xid 3, space manager +
      free-queue trees + object map + volume all clean). The device seed is a raw byte
      copy because CLI format-raw is hard-gated behind structured cert evidence +
      hardware proof (by design); the grow reads geometry from the on-device NXSB, so
      how the container arrived does not matter. This closes the raw-device I/O path
      for the ea3ee59 grow fix.

--------------------------------------------------------------------------------
## WORKSTREAM 1 -- broaden the live cert (find remaining real-Apple defects)

Status: DONE 2026-08-10. Exercised every wave A-G path against genuine Apple metadata that
the first pass did not cover. ONE real defect found (the grow bug, already fixed above); no
others. All clean on real Apple containers (apfsck kernel-free oracle + Apple kernel fsck).

- [x] Snapshot ops: harvesting an APPLE-created snapshot on an external volume is blocked --
      the VM has SIP ENABLED (csrutil status: enabled), so fs_snapshot_create is unavailable
      and tmutil localsnapshot only snapshots the boot set. Instead certified the stronger
      direction: S.A.K. commit-image-snapshot-create/-delete/-revert on a REAL single-chunk
      Apple container, then Apple's kernel fsck_apfs walked each snapshot by name+xid clean:
      snapAB "snapshot 1 of 2 (sakA, xid 6)" + "2 of 2 (sakB, xid 7)" container OK; snapDel
      "1 of 1 (sakB)" (sakA correctly gone); snapRev both present, OK. (Reading an
      APPLE-created snapshot still wants a SIP-off Mac -- carried as a residual.)
- [x] Chained mutations: resize pipeline on a real multi-chunk Apple container
      (grow 256->512 -> shrink 512->256 -> grow 256->768 -> shrink 768->256) and a COW
      pipeline on a real single-chunk Apple container (patch -> insert -> write -> delete),
      each output re-fed -- apfsck clean at EVERY step.
- [x] Deeper / larger tree: a real Apple container with 800 root files + a depth-3 nested
      dir -- list-image returned all 801 entries, no blockers, no wave B node-budget trip.
- [x] Multi-volume: a real 1 GiB Apple container with two volumes (VOL1 + VOL2 via diskutil
      apfs addVolume; a 256 MiB container caps at 1 volume, nx_max_file_systems=ceil/512MiB).
      list-image + import-image correctly resolve the first volume (wave C target-volume oid)
      and re-emit apfsck-clean.

At the August 10 checkpoint, flat multi-chunk import re-emit was apfsck-clean, while in-place
COW on a real MULTI-chunk internal pool failed closed at F16. WS3c below subsequently implemented
and certified the foreign-pool in-place path; that former refusal is not a current limitation.

Residual carried to WS1-followups: reading an APPLE-created snapshot chain (needs a SIP-off
Mac to harvest one); the physical MacBook rig (10.10.11.38) or a VM SIP-disable is the path.

--------------------------------------------------------------------------------
## WORKSTREAM 2 -- import metadata fidelity (wave G / F1 completion)

Status: DONE 2026-08-10 (commit 2a2412c). Defect was CONFIRMED on the live rig
(import-image reset an adopted real Apple file's owner/group/mode/times/bsd_flags to
generated defaults -- a 0640 file re-emitted as 0644, non-default owners lost). Threaded
the recovered inode identity end to end, reusing the wave G applyRecoveredInodeMetadata
already in the writer. Each layer additive + sentinel-guarded, so the generated path stays
byte-identical (full Release ctest 225/225).

- [x] Reader: parseInodeRecord now reads owner(0x48)/group(0x4C)/bsd_flags(0x44)/times
      (0x10/0x18/0x20/0x28) into InodeRecord; PartitionApfsFileEntry exposes them with a
      has_inode_metadata gate. All offsets are within the value_length >= 0x5C bound.
- [x] CLI: ImportedFile carries the metadata from the listing entry; the optional added
      --file-name file has none -> has_metadata false -> generated defaults.
- [x] Writer: PartitionApfsImageFileInsertCommitRequest += preserve_inode_metadata + eight
      scalars; commitImageOnlyFileWrite builds an ApfsRecoveredInodeMetadata and threads it
      ApfsRootFileWriteRequest -> ApfsFileInsertRequest -> payload -> applyRecoveredInodeMetadata.
- [x] Live re-cert: imported a real Apple container whose files were chowned 502:80 mode
      0640 and 503:81 mode 0600 -- the re-emit preserved those exact owner/group/mode
      (verified via diskutil enableOwnership + stat) and the container fsck_apfs was clean;
      host apfsck clean for the single- and multi-chunk imports.

--------------------------------------------------------------------------------
## WORKSTREAM 3 -- foreign multi-chunk in-place COW + grow increments

Status: DONE 2026-08-31. Genuine Apple 2-chunk and 135-chunk/2-CIB containers passed the full
chained COW matrix, host apfsck, Apple fsck before mount, kernel read-back, and Apple fsck after
kernel continuation. The multi-CIB shrink inverse also passed.

- [x] WS3a HONEST MESSAGE (commit 3789c41): the nextIpSlot refusal now names both real
      causes -- "in-place file mutation of a real multi-chunk Apple internal pool is not yet
      supported (use import-image or resize); on a S.A.K.-generated container this indicates
      checkpoint corruption" -- instead of the bare "not a valid rotation slot". No behavior
      change; still fails closed. Verified it fires with the new text on a real multi-chunk
      Apple container.
- [x] WS3b FULL SINGLE-CHUNK GROW (commit 3789c41): a container at exactly one full chunk
      (32768 blocks / 128 MiB) could not grow (the chunk-adding path wants a chunk-0 tail a
      full chunk does not have). Now routed through the multi-chunk-source path (pool in the
      first grown chunk). Certified on a real Apple 128 MiB container: grows to 256/384/512
      MiB are apfsck-clean and fsck_apfs "container appears to be OK" on the macOS kernel with
      all files sha-preserved. Sub-chunk sources unchanged; 225/225.

- [x] WS3c FOREIGN MULTI-CHUNK IN-PLACE COW -- CLOSED 2026-08-31 (corruption-critical,
      dedicated pass). The LANDED and CERT records below describe the completed path.
      PRE-FIX INVESTIGATION (historical): in-place COW file mutation (patch/insert/write/delete)
      on a real MULTI-chunk Apple internal pool failed closed at nextIpSlot, per WS3a.
      That refusal was safe, but the feature still needed implementation at that checkpoint.
      WHY IT REQUIRED A DEDICATED PASS, not a quick reuse: the resize foreignOverflow machinery is
      OVERFLOW-specific -- it is entered only when a mutation SPILLS past chunk 0 (the boundary
      chunk allocation at partition_apfs_writer.cpp reanchorForeignOverflowAllocation (line
      10936; the name here was configureOverflowAllocation, which exists nowhere), which sets
      ctx->foreignOverflow). A small file mutation on a multi-chunk container never spills, so
      it takes the GENERAL ring rotation (computeIpRotation -> nextIpSlot -> advanceCheckpoint),
      which is hard-coded to the S.A.K.-generated 3-slot co-located ring (cib0Base + k*stride,
      kIpSlotCount=3). Apple's real multi-chunk pool instead uses a 16-slot ip_bm ring
      (ip_bm_base) with the cib at ip_base+8 -- a different structure the generated model cannot
      represent. Teaching the GENERAL rotation to detect a foreign IP layout and drive the real
      ip_bm ring (allocate the new cib/bitmap from real free IP blocks, advance the real ring
      slot, build the used-set from the live IP bitmap) for EVERY in-place commit is the real
      work -- comparable in scope + risk to the original wave E2 foreignOverflow effort, and it
      must be certified byte-for-byte against real Apple containers before it can ship (a wrong
      rotation silently corrupts live Apple metadata). Before WS3c landed, the supported
      alternatives were import-image (flat root files) and resize.
      PRE-FIX DESIGN SKETCH: (1) in loadFsCommitContext, run the foreign-IP probe (foreignIpGeometryInRange
      / the spaceman ip_base+ip_bm_base read) unconditionally, not just on the overflow path, and
      set a ctx.foreignIp flag + the real ring geometry. (2) generalize computeIpRotation: when
      ctx.foreignIp, compute the next real ring slot from ip_bm_free_head/tail + the live slot
      (probe-layout already decodes these) instead of nextIpSlot's 3-slot model. (3) allocate the
      new cib / chunk-0 bitmap from real free IP blocks (ip_base+ip_block_count onward) and build
      the IP used-set from the live IP bitmap. (4) cert on the rig: patch/insert/write/delete on
      real 256 MiB + multi-CIB Apple containers, apfsck + Apple kernel fsck clean, chained.
      LANDED: foreign detection is authenticated and persists by the volume superblock's
      formatted_by provenance, not by a CIB address that can later resemble the generated ring.
      New metadata copies come from the real IP bitmap plus the IP queue's two-checkpoint window;
      the rebuilt queue consumes aged ghosts and enqueues old live COW blocks. Every live CAB,
      CIB, and nonzero ci_bitmap_addr is authenticated, marked-used, and excluded.
      CERT: genuine Apple 256 MiB and 18,043,854,848-byte (135 chunks, 2 CIBs) sources; chained
      insert xid 4->5, patch 5->6, replace 6->7, delete 7->8. Host apfsck clean at every step.
      Apple fsck_apfs clean pre-mount and post-kernel at every step; kernel read-back exact and
      neighbor data preserved. Evidence `external.apfs-foreign-multicib-cow`.
- [x] WS3c-2 -- CLOSED 2026-08-31. The xid-8 genuine Apple multi-CIB chain result shrank from
      18,043,854,848 to 17,179,869,184 bytes (135 -> 128 chunks; still multi-CIB), xid 8->9.
      Host apfsck clean; Apple fsck clean before mount; kernel read-back preserved replacement +
      neighbor and absence; kernel advanced to xid 12; Apple fsck clean again. This also exposed
      and fixed the CLI binding that ignored --new-size-bytes for commit-image-resize.
      FINAL LOCAL GATE: all changed-file pre-commit hooks passed. Release build exit 0. The first
      full CTest run was 261/262 and exposed the generated >1.35 TiB classifier regression; the
      existing failing test was the red proof. After the fix, the full core binary passed and a
      fresh complete CTest run passed 262/262 in 627.25 seconds.

--------------------------------------------------------------------------------
## v0.9.4 ROUND (lane L7, 2026-11-16) -- workstreams 1-3 reopened on the physical MacBook

Owner, 2026-11-16: workstreams 1-3 are to be fully implemented for v0.9.4, with macOS's own
fsck_apfs and diskutil as the judge. The August rounds ran on the macOS 26.6 VM; this round runs
on the physical cert MacBook (MacBookPro15,1, macOS 15.7.9 24G830, SIP disabled, AMFI boot-arg),
against genuine Apple containers made there with `hdiutil create -layout NONE -fs APFS`, each
checked by `fsck_apfs -n` on an `-nomount` attach before and after a kernel read-write mount that
writes a file (scripts kept in the lane's scratch; recipes in the quick reference below). Apple
snapshots are made by an ad-hoc-signed program holding com.apple.private.vfs.snapshot, run as the
user (no root), as the quick reference describes.

WS1 findings (genuine Apple metadata, v0.9.3 bytes):
- [x] EVERY in-place commit reset every existing directory -- and the volume root and private
      directory -- to root:wheel 040000 with generated times, no bsd flags and no named
      attributes. Apple fsck_apfs still called the volume OK, so no oracle caught it: a 0700
      502:80 directory came back world-readable 0755 0:0, a 1777 hidden directory lost its sticky
      bit, its hidden flag and its xattr. Fixed: recoverTreeInodeStates recovers every existing
      directory's identity and embedded attributes (one leaf walk) and every in-place rebuild site
      goes through buildPreservedFsTreeNodes; a directory whose inode is missing fails closed
      (only the one this commit creates keeps the generated inode). Test
      apfsWriter_inPlaceCommitsPreserveAppleDirectoryMetadata on the new genuine fixture
      tests/fixtures/apfs/apple-dirmeta-64m.dmg.gz. Live: a 256 MiB Apple container through insert,
      directory-create under the 0700 directory and delete -- the kernel's view differs from the
      source only by those three changes; Apple fsck OK before mount and after kernel continuation.
- [x] EVERY in-place mutation of a genuine 64 MiB Apple container refused ("foreign internal-pool
      commit: no reusable block is available"). Apple sizes the internal pool at exactly three
      copies per object (6 blocks); the allocator reused an IP free-queue run only when it was two
      checkpoints older than the LIVE xid, one checkpoint stricter than the advance that retires
      the run, so nothing was ever reusable. foreignIpRunReusable now uses the advance's own test
      (xid <= newXid - 2): the live checkpoint and the one before it keep every block. Covered by
      the same test (its insert is the first in-place commit on a 64 MiB Apple pool).
- [x] Apple-MADE snapshots (the August residual): a container with two kernel-made snapshots
      (appleA xid 4, appleB xid 6, files changed between them) went through a S.A.K. insert, a
      S.A.K. patch, deleting Apple's appleA, and reverting to appleB. Apple fsck OK on all four
      before mount and after kernel continuation; each snapshot mounted read-only
      (`mount_apfs -s`) with exactly its harvest-time contents; the revert completed on mount to
      appleB's tree with both snapshots kept. No defect.

WS2 findings (import-image, v0.9.3 bytes):
- [x] import refused every volume macOS had ever mounted (.fseventsd is a directory and import was
      flat-root only), dropped every named attribute, re-emitted compressed files plain while
      keeping UF_COMPRESSED (the kernel then looks for a decmpfs attribute that is not there), and
      could not carry a symlink, a hard link, or the root directory's identity. Fixed:
      sak::PartitionApfsImporter (src/core/partition_apfs_import.cpp) walks the whole tree and
      re-emits every directory, file and symlink with owner, group, mode, flags, times and embedded
      attributes; root hard links keep one inode; the root's identity rides on a same-name label
      commit. It REFUSES, never imports partly: more than one volume, a case-sensitive volume,
      snapshots, data-stream attributes, special files, hard links below the root. Compressed and
      sparse files come back plain with identical content (reported). New writer support: symlink
      insert (`symlink_target`), directory-create and label commits that adopt an identity, and
      commit-image-file-write now refuses the request fields it used to ignore (attributes, sparse
      size, parent directory). Tests apfsImport_rebuildsAppleTreeWithIdentityAndAttributes,
      apfsImport_refusesWhatItCannotReproduce, apfsWriter_fileWriteAndInsertRefuseWhatTheyCannotCarry
      on two new genuine fixtures. Live: ten genuine fixtures (identity, xattrs, compression,
      sparse, symlink, hard link, empty file, nested directories, case-sensitive, two volumes);
      the eight importable ones are Apple-fsck-clean before mount and after kernel continuation and
      the kernel's view equals the source's except the documented compression flag; the
      case-sensitive and two-volume sources are refused with their reason.

WS3 findings (grow increments, v0.9.3 bytes):
- [x] Any grow of a genuine macOS 15 multi-CIB container (17 GiB, 2 CIBs) refused ("a reclaimed
      block outside chunk 0 is not supported"), because its main free queue holds aged runs in far
      chunks. Fixed: a grow keeps such runs queued (advanceGrowMainFreeQueue) instead of reclaiming
      them -- their blocks stay marked used in their own chunks, the CAB-tier precedent. Test
      apfsWriter_growKeepsFarChunkFreeQueueRunsQueued on the new genuine block map
      tests/fixtures/apfs/apple-farfq-multicib-17g.bin (grow 17 -> 18 GiB, then a foreign insert).
      Live: grows of genuine Apple containers by amounts that are not whole chunks -- 256 MiB
      +1 MiB, 256 MiB -> 384 MiB + 12 KiB, a +1 MiB grow chained on a grown output, the 17 GiB
      two-CIB container into a third CIB (31.75 GiB + 1 MiB), and the far-free-queue container
      to 18 GiB -- all Apple-fsck-clean before mount and after kernel continuation, the kernel
      reporting each new size, every file's hash equal to its harvest-time value.
- [x] A grow smaller than the relocated internal pool (+1 block) refused with a bare "would overrun".
      DESIGN DECISION, not a format limit: a chunk-adding grow lays the relocated pool at the old end,
      the only space every source has free, so the smallest reachable size is the fixed point of
      old + pool(new) (minimumPoolRelocatingGrowBlocks). Placing the pool inside existing chunks would
      mean rewriting live chunk bitmaps in the same commit -- possible in APFS, not done here. The
      refusal states the minimum in bytes; test apfsWriter_growBelowPoolMinimumRefusesAndRemovesItsOutput
      (one block below refuses, the minimum commits). Live: the 256 MiB Apple container's minimum is
      +48 KiB; one block less refused and left no file, the minimum grow was Apple-fsck-clean before
      mount and after kernel continuation, every file hash unchanged.
- [x] A failed in-place commit left its output image behind (a full-size copy of the source). Every
      public image commit now holds an ApfsScratchOutputScope that removes what copyToScratchImage
      created unless the commit ends ok (same test; drilled).
- [x] Entries S.A.K. creates carried one fixed 2026-06-11 time (inode times and drec date_added). They
      now carry the current time through a writer clock that only tests pin (setClockForTesting, test
      hooks only); test apfsWriter_createdEntriesCarryTheClockTime. Live: a created file and folder
      stat on the Mac at the commit's own second (birth, modify, change, access); an untouched file
      keeps its time.
- [x] An EXISTING entry's directory-record date_added (Finder's Date Added) was re-stamped on
      every in-place rebuild, metadata loss of the directory-identity kind (commit 4b7ed34d). The
      reader exposes each entry's date_added, every rebuilt file and directory record carries its
      own, and only a new entry gets the commit's time; import carries the source's. Test: the
      directory-identity test compares date_added for the root, every directory and an untouched
      root file; drill d13 (every record takes the clock) RED on a clean build, GREEN after
      restore. Live (MacBook, getattrlist ATTR_CMN_ADDEDTIME, to the nanosecond): an unrelated
      insert into the genuine Apple WS1DM container with the clean CLI kept root.txt, shared and
      shared/s.txt exactly, the new file carried the commit's second, and Apple fsck was clean
      before mount and after kernel continuation.
- [x] A hard link's second name was still re-stamped (APFS keeps date_added per NAME, in
      j_drec_val; the sibling record holds only parent and name), and a patch re-stamped the
      patched name (commit 2b22d886). Each recovered name now takes its own date from the
      collected tree (recoverNamedSiblings), the extra names' records carry it, the primary takes
      its own (it may be another name than the entry the walk met first), a hard-link rename keeps
      it as a single-name rename does, a patch keeps every name's, and import passes the source's
      date_added on the hard-link commit. Test: apfsWriter_inPlaceCommitsKeepEachHardLinkNamesDateAdded
      on the genuine Apple import fixture: an insert, patches of hard2.txt and owned.txt, renames
      of both names (the primary to primary.txt, whose key hash sorts after the other name's, so
      the next walk meets the second name first) and two deletes; the import test no longer masks
      a second name's date. Drills, each alone on a clean build, all RED, GREEN after restore: d14
      (extra names drop the date), d15 (sibling dates not filled), d16 (a patch re-stamps the
      patched name), d17 (a hard-link rename re-stamps), d18 (the primary keeps the first-walked
      entry's date; GREEN until the test renamed the primary) and d19 (import drops the second
      name's date). Live: on the genuine Apple hard-link container WS2HL, after an unrelated insert and
      then a patch of h2.txt with the clean CLI, h1.txt and h2.txt each kept its own Date Added to
      the nanosecond (they differ by 74 ms), stayed one inode with two links and the patched
      content, and Apple fsck was clean before mount and after kernel continuation.
      DESIGN DECISION: a file write that REPLACES an existing name builds a new inode (one
      checkpoint, delete plus insert, a new birth time), so that name takes a new Date Added, as a
      Finder replace does.
- [x] Four import messages read "snapshot(s)", "data-stream attribute(s)" and "sparse file(s)"
      (test_plural_placeholders red in T2); they use sak::countOf now (commit b9e23119).

--------------------------------------------------------------------------------
## WORKSTREAM 4 -- infra / gate backlog (no live rig needed)

Status: IN PROGRESS. Not APFS. Carried from the R5 campaign. Two gates wired this pass;
the rest is a debt-reduction + test-infra program (multi-session, much of it cosmetic).

- [x] ASCII-only gate wired (commit 7f48e91). scripts/check_ascii_only.ps1 already scanned
      every tracked text file but was never in .pre-commit-config.yaml; normalized three
      residual source comments (two U+2404 control-pictures for the HFS NUL-prefix, an em
      dash, a Cyrillic homoglyph) so the whole tree is clean (1467 files) and wired the hook
      (self-excludes binary + vendored/evidence; runs on changed files only).
- [x] GUI style-token gate wired (commit 2bee958). Its one residual was a QColor::rgba()
      method call folded into a pixmap cache key, not a raw color literal; the matcher now
      excludes a `.`/`::`-prefixed call, debt is zero, hook wired.
- [x] Three gate scripts carried real debt -- ALL THREE REACHED ZERO AND ARE WIRED as blocking
      pre-commit hooks (sections 6d/6e/6f of .pre-commit-config.yaml, each carrying a comment
      recording how its debt was cleared). Re-run 2026-08-27: all three exit 0.
        check_gui_magic_numbers.ps1        18 -> 0  (folded into sak::ui margin/spacing tokens
                                                     and per-file Files-xaml metric constants)
        check_gui_stylesheet_literals.ps1  74 -> 0  (QSS moved into
                                                     file_explorer_style_constants.h and
                                                     rich_text_constants.h)
        check_magic_numbers.py            452 -> 0  (named across the tree; the on-disk-format
                                                     and crypto modules stay exempt in the
                                                     script, where hand-naming byte offsets is
                                                     high-risk churn against certified output)
      This item stayed marked open for seventeen days after the work landed. Recorded because
      it is the mirror of R5-IDX-6: there, unwritten dispositions made finished work look open
      and invited a re-triage; here, a stale line made a wired blocking gate look unwired. Both
      cost the same thing -- the next reader cannot trust the status without redoing the check.
- [ ] clang-tidy backlog -- MEASURED 2026-08-30: 5,624 unique findings across 301 first-party
      TUs, not the ~995 recorded here. The bulk is the owner-scoped style tier (2,371
      pro-bounds container access, 872 designated initializers, 307 anonymous namespace).
      All 46 bug-shaped findings were triaged with an adversarial second pass: zero real
      defects. Still a fix program, but a style one. PROGRESS 2026-08-31: the first safe
      designated-initializer slice cleared all 3 findings in
      `src/actions/optimize_power_settings_action.cpp`; formatter, lizard, target build, and
      target CTest passed. The naming gate's prior zero was then proven false: 147/147 TUs had
      processing failures hidden by disabled clang diagnostics. The gate now strips only 588
      driver-only flags and rejects unhealthy/incomplete analysis. Seven PS5.1/PS7 tests pass;
      all 10 initial unused-const/parameter diagnostics are cleared. Wave 2 then fixed all 68
      logged/newly-exposed missing-field diagnostics, 9 newly revealed dead constants, 2 local
      names, nested default-config construction, and generated MOC preparation. The real non-core
      gate now passes 150/150 TUs with zero compiler/processing errors and zero naming findings.
      Core's earlier 5,271-name count was not health-certified and is superseded. PROGRESS
      2026-09-02: the first core naming slice made scan health machine-verifiable: the gate now
      rejects any processing/compiler error or incomplete TU run, deletes stale results before
      scanning, and publishes its JSON count only after a healthy pass. The current pass analyzed
      156/156 core TUs with zero processing/compiler errors and measured 5,274 unique findings
      across 89 files. Eight one-finding TUs are now clean and permanently ratcheted:
      `bzip2_decompressor.cpp`, `gzip_decompressor.cpp`, `xz_decompressor.cpp`,
      `deleted_item_scanner.cpp`, `email_export_worker.cpp`, `network_transfer_runner.cpp`,
      `package_internalization_engine.cpp`, and `pdf_email_writer.cpp`. The second safe slice cleared
      eight more one-finding TUs: `conversion_report_generator.cpp`,
      `email_report_generator.cpp`, `input_validator.cpp`, `iso_analyzer.cpp`, `recycle_bin.cpp`,
      `thermal_monitor.cpp`, `user_data_manager.cpp`, and `vulnerability_scanner.cpp`. A healthy
      156/156-TU proof pass established zero findings in those files before the manifest expanded;
      the final healthy pass now measures 5,244 findings across 80 files and enforces 16 clean TUs.
      The wider core naming and style backlog remains open.
      PROGRESS 2026-09-04: the configured gate is healthy on 150 non-core and 157 core translation
      units, measuring 5,235 core-body findings and preserving sixteen clean translation units.
      A separate Windows header-filter probe exposes an additional coverage gap: 382 naming
      findings across sixteen headers from one translation unit were hidden by the configured
      path filter. This is a lower bound; header-filter correction, negative gate coverage and
      direct header naming cleanup remain INCOMPLETE in the R5 owner document. The configured pass
      must not be described as header-clean.
      The completed read-only 307-TU inventory now measures 3,098 unique naming findings across
      117 source headers, plus ten generated-version findings owned by cmake/version.h.in.
      It excludes tests-only or unreachable headers; exact counts and scope remain in R5.
      v0.9.4 PHASE A 2026-11-16 (lane L6, owner: the whole backlog for v0.9.4): the header gap is
      closed and the backlog is held by a ratchet while phase B burns it down.
      `.clang-tidy`'s HeaderFilterRegex now accepts either separator (clang names a header
      `<root>\include\sak/x.h` on Windows, which the old `include/sak/.*` never matched: one
      partition_safety_validator.cpp probe on testpc2 showed 88 findings with the committed filter
      and 115 with the fixed one, the 27 more all in include/sak headers). The naming gate keeps
      its translation-unit scope. `scripts/clang_tidy_ratchet.py` holds every finding of the root
      config (core and naming included) in `scripts/clang_tidy_baseline.txt` by file, check and
      identity: T2 analyzes the translation units a push changes, T4 all of them; a new finding
      fails even at an equal total, a fixed one fails until the baseline is lowered.
      Measured on testpc2 (main f2c45ff9, LLVM 23.1.3, 330 TUs,
      no compiler error): 20,660 findings in 675 files (15,533 in sources, 5,127 in 378 headers), 108
      checks; naming 8,469 (core 5,292, headers 3,177 in 116 files, non-core 0; PANEL-6 is 116 of
      them). On the 2026-08-30 terms (core naming off, no headers) the count is 10,241, not 5,624:
      LLVM 23 added or widened readability-trailing-comma (2,797), redundant-lambda-parameter-list
      (806), misc-const-correctness (755) and portability-avoid-pragma-once (371). All in
      `scripts/clang_tidy_baseline.txt`; docs/RELEASE_READINESS.md "v0.9.4 lane L6, phase A".
      Phase B plan, by check, by file and by owner lane: docs/QUALITY_BURNDOWN.md.
      v0.9.4 PHASE B 2026-11-17 (lane L6, on files no other lane changes): batch 1 (a19b94c3,
      20,660 to 20,649) and batch 2 (9740a549, to 20,619), built and tested on testpc2. Owner: the
      unchecked-container-access, enum-size and throwing-static-initialization checks come after
      v0.9.4 (held by the ratchet, not suppressed); naming and nodiscard after the lanes merge;
      portability-avoid-pragma-once is off (coordinator decision; efbde365, 20,619 to 20,248,
      exactly its 371 rows). Waves A and B (clang-tidy's own
      fix-its, filtered to L6-only files and to edits the ratchet can take) and google-runtime-int
      follow; decisions and procedure in docs/QUALITY_BURNDOWN.md, "Phase B so far".
- [x] cppcheck-suppression audit -- DONE, corrected 2026-08-31. All 26 inline suppressions were
      re-checked with inline suppressions disabled. Three genuinely suppressed nothing and remain
      removed. A real template-instantiating include-path run later proved two `strong_index.h`
      function suppressions live (four inconclusive by-value parameter findings), so those two are
      restored with the single-integer calling-convention reason. `cppcheck_suppressions.txt` holds
      six file entries, not the 26 recorded here. See R5-IDX-3 in
      docs/archive/CODEX_REVIEW_5_REMEDIATION.md for the method, the measurement holes, and the
      whole-project gate gap it exposed.
- [ ] Test-infra program (each a dedicated effort): G14 coverage ledger, G18 mutation
      testing, fuzz harnesses, fault injection, G20/G21 remaining gate wiring.
      v0.9.4 PHASE A 2026-11-16 (lane L6): the G14 ledger and the G18 sweep exist and are measured.
      G14: `scripts/coverage_ledger.py` folds clang-cl source-based line AND branch coverage of
      every native product suite into subsystems (`scripts/coverage_subsystems.json`) and holds
      `scripts/coverage_baseline.json` (no subsystem falls; a new file meets its subsystem's
      floor); the nightly's coverage job runs it (docs/COVERAGE_BASELINE.md). Measured 2026-11-17 (testpc2, main f2c45ff9, 261 tests, binaries proven
      fresh): 45.0% of lines, 35.9% of branches over 13 subsystems, ai 74.6 / 63.4 down to
      partition-safety 17.2 / 12.9 (line / branch %); tolerance 0.5 points (2.0 for
      elevation-and-process-containment), from two pairs of identical runs. Drill: the run
      without test_ai_orchestrator fails the ledger (ai lines 74.59% to 71.77%).
      G18: `scripts/mutation_sweep.py` generates mutants from operator rules (ROR, LCR, UOI, COND,
      BOOL, AOR, SDL) over the high-risk subsystems and runs each through the existing harness
      (`run_mutation_test.py --sweep-report`), holding each subsystem's score and survivors in
      `scripts/mutation_sweep_baseline.json`; the nightly runs it on manual dispatch. No
      established C++ mutation tool runs on this MSVC/Windows product (Mull and Dextool need a
      clang-built Linux or macOS toolchain). Measured 2026-11-17 (testpc2, RelWithDebInfo): command-guard
      79.7% (47 killed, 12 survived, 6 did not compile; all 65), cleanup-guard 91.7% (33/3/4;
      40 of 69), redaction 82.4% (28/6/6; 40 of 98), credential-store 72.4% (21/8/1; 30 of
      119); a mutant that does not compile is never counted as killed. partition-safety 96.3%
      (26/1/3; 30 of 750), measured 2026-11-17 once b85ecc78 put RelWithDebInfo tests beside the
      program (tools bundle and sak_script_types.dll); its one survivor is a proven equivalent
      program (docs/QUALITY_BURNDOWN.md). leftover_cleanup_item_guard.h has no
      direct test and is not swept. Drill: one killing test skipped, the sweep fails on the
      new survivor; restored, it passes. Survivors and the phase B plan:
      docs/QUALITY_BURNDOWN.md.
      PROGRESS 2026-08-31: WS3c's six manual red drills are now two registered mutation catalogs.
      The ratchet now validates 33 catalogs / 289 mutants (282 killed, 7 proven equivalent),
      including 15 newly permanent AI package/prompt/provider/offline/OpenAI guards; every new
      mutant was killed and production sources restored. G14 fuzz/coverage, fault-injection, and G20 are
      already closed in the R5 owner doc; remaining work is the broader G18/G10-12 mutation surface
      plus G21-7 fresh-host/hosted execution. G21-2 route parity itself is closed: the live gate
      verifies 44 custom scripts, 8 generic hooks, 44 CI routes, and full-history gitleaks.
      R5-IDX-7 is also closed: 17 Apple capability rows and 2 full-driver track gates are now
      machine-owned, four claim docs are citation-gated, route parity is 44/8/44, and the final
      Release gate passed 263/263 in 652.72 seconds.
      Latest R5 review batch: 46 mutation catalogs / 375 mutants (369 killed, six equivalent).
      PROGRESS 2026-09-02: three existing core seams now have permanent catalogs:
      `app_installation_busy` (four mutants), `user_profile_restore_selection` (five), and
      `elevated_task_dispatcher` (six). All 15 compile and are killed by their existing focused
      tests, with zero survivors or new test holes. The ratchet now validates 49 catalogs / 390
      mutants (384 killed, six proven equivalent), and all three production sources restored
      byte-for-byte after the drills.
      PROGRESS 2026-09-02: `ai_command_guard` adds one permanent 18-mutant catalog. All 18
      compile-valid mutants are killed by the exact guard suite and production is restored
      byte-for-byte, bringing the ratchet to 50 catalogs / 408 mutants (402 killed, six proven
      equivalent). The S.A.K.-authored LZFSE C shim is also removed from the vendor `/w` boundary
      and compiled under `/W4 /WX`; the C/C++ hook filters, cppcheck language selection, and
      whole-project suppression reveal now cover it and every future first-party `.c` source. Its
      four old snake-case ABI names were fixed directly; the healthy naming gate now covers 157/157
      core TUs with 5,266 findings and 16 ratcheted-clean TUs, two findings below Wave 27. All
      whole-tree pre-commit hooks pass; Release build exit 0; full CTest 273/273, zero failures,
      887.66 seconds.
      PROGRESS 2026-09-02, WAVE 29: the command-guard catalog expands by two API-invariant mutants,
      and two new prompt-role catalogs plus two assembler mutants prove stored context cannot enter
      trusted instructions. All 14 additions are killed and restored, bringing the ratchet to 52
      catalogs / 422 mutants (416 killed, six proven equivalent). The healthy naming gate covers
      157/157 core TUs with 5,264 findings and 16 ratcheted-clean TUs, two below Wave 28. All
      whole-tree pre-commit hooks pass; Release build exit 0; full CTest 273/273, zero failures,
      771.90 seconds.
      PROGRESS 2026-09-02, WAVE 30: ten typed-access-mode mutants and two shared tool-error mutants
      are all killed and restored, bringing the ratchet to 53 catalogs / 434 mutants (428 killed,
      six proven equivalent). All 27 controller parameter findings were fixed; the full healthy
      naming gate now covers 157/157 core TUs with 5,244 findings across 80 files and 16
      ratcheted-clean TUs. All whole-tree pre-commit hooks pass; Release build exit 0; full CTest
      273/273, zero failures, 738.00 seconds.
      PROGRESS 2026-09-04, WAVE 31 LOCAL GATE PASSED: partition controller/modal/restore and AI
      trust-boundary catalog additions have focused execution proof. The owner-observed Change
      Cluster Size modal
      hang exposed a test callback that returned on assertion failure without closing its dialog.
      Scoped dialog cleanup and failure-reporting watchdogs now bound that path. The mutation
      runner retains logs and refuses timeout, no-test, compilation, and restoration-build failures;
      sixteen registered Python cases and seven isolated negative drills prove those runner guards.
      Complete Release build and all 276 CTests pass, with 27 reviewed runtime skips kept visible.
      Inventory is 61 catalogs/595 entries, not a rerun claim for all historical entries. Full-file
      follow-up found required recovery and ledger integrity fixes; Windows header naming and
      app-driven Restore Image VM proof also remain INCOMPLETE. Current item status stays in R5.
      WAVE 23 FINAL GATE: all changed-file hooks passed; naming passed 151/151 non-core TUs clean
      and 156/156 core TUs healthy with 5,266 findings across 81 files and 16 clean TUs enforced;
      full clang-cl coverage build exit 0; Release build exit 0; full CTest 268/268, zero failures,
      724.64 seconds.
      Current plan-archive/doc-gate/clang slice: all pre-commit hooks passed; Release build exit
      0; full CTest 265/265, zero failures, 804.48 seconds.
      Suppression direct-fix wave 1: all changed-file hooks passed; Release build exit 0; full
      CTest 266/266, zero failures, 820.46 seconds.
      Non-core clang-health wave 2: real naming gate passed 150/150 healthy TUs; all changed-file
      hooks passed; Release build exit 0; full CTest 266/266, zero failures, 878.41 seconds.
      Failure-silence wave 3: production error/failure-silencing patterns reached zero; all
      changed-file hooks passed; Release build exit 0; full CTest 266/266, zero failures,
      760.35 seconds.
- [x] Branch protection -- CLOSED BY OWNER DECISION under R5-G21-6. The owner explicitly dropped
      this requirement; it is not deferred work and does not block the campaign.

--------------------------------------------------------------------------------
## Cert rig quick reference (reuse)

- macOS VM 10.10.11.102 (macOS 26.6, apfs_kext 2811.160.7). Credentials (user, password and
  the plink/pscp `-hostkey` fingerprint) live in the UNTRACKED temp/creds.md, never here: this
  file is committed, so a password written into it is a password in the repository. The plink
  and pscp invocations take `-hostkey <fingerprint> -pw <password>` from there.
- Harvest a bare Apple container: `hdiutil create -size N -layout NONE -fs APFS x.dmg`
  (NXSB at block 0, no GPT; the .dmg extension is required). Attach, `diskutil
  enableOwnership` if testing owner, populate, detach, pscp to Windows.
- Host apfsck (kernel-free oracle): `wsl -d archlinux -u root -- /root/apfsprogs/apfsck/apfsck
  -cw <img>` via the PowerShell tool (Git Bash mangles /root,/mnt). EXIT 0 == clean.
- Mac fsck without kernel-mutation confounder: `hdiutil attach -nomount` then
  `fsck_apfs -n /dev/r<container>` BEFORE any mount (a rw auto-mount advances the checkpoint).
- Physical USB raw-block cert available after 4:30 PM PST if image-level is not enough.
- Physical cert MacBook (address and account in the untracked AGENTS.local.md; no credential
  here). Everything above runs WITHOUT root on image files: `hdiutil attach -nomount`, then
  `fsck_apfs -n /dev/r<image whole disk>`, `diskutil apfs listSnapshots`, mounts as the user.
  Root is needed only to `chown`/`diskutil enableOwnership` a fixture and to `mount_apfs -s` a
  snapshot. Apple-made snapshots: compile a small C program calling `fs_snapshot_create`,
  `codesign -f -s - --entitlements` it with com.apple.private.vfs.snapshot, run it as the user on
  a mounted image volume (SIP is off and AMFI is relaxed on this Mac only).
- Shipping a large sparse image: send only its non-zero 1 MiB blocks and rebuild a sparse file on
  the far side (the lane's spack.py); a 17 GiB container moves as about 300 MB.
- Finder's Date Added of an entry on a mounted image: getattrlist with ATTR_CMN_ADDEDTIME (a
  struct timespec; print tv_nsec too, names made in the same second differ only there). `mdls
  kMDItemDateAdded` prints (null) because image volumes are not Spotlight-indexed.

--------------------------------------------------------------------------------
## L7 status (2026-11-17)

Branch v094-l7-apple, local commits only. The Date Added work closed: 4b7ed34d (existing entries),
2b22d886 (hard-link names and patch), b9e23119 (import counts). Builds and tests ran on testpc2
(W:\l7); the Mac proofs on the physical MacBook (~/l7-work). Round 4's T2 labels there (BUILD EXIT
0, standard-user console session, -j 3): 335 tests, 4 failed, 2 skipped (test_startup_budget,
test_single_instance_app, as everywhere). test_plural_placeholders was this lane's (fixed in
b9e23119); the other three fail only in that context and pass in CI's T2: test_bandwidth_tester
(netsh for the firewall rule is denied to a standard-user token), test_run_lizard_js_baseline
(lizard is not on that session's PATH) and test_partition_manager_rig_pc_target (timed out at
305 s under other lanes' builds). test_partition_manager_core passed in 344 s, inside Qt's
per-function limit, so no rerun with a raised QTEST_FUNCTION_TIMEOUT was needed.
