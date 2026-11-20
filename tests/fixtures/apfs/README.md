# APFS binary fixtures

`foreign-apple-256m.dmg.gz` is a deterministic gzip (`gzip -9 -n`) of a genuine Apple-created
256 MiB raw APFS container. It was created on the pinned macOS 26.6 VM on 2026-08-31 with:

```text
hdiutil create -size 256m -layout NONE -fs APFS -volname SAKWS3C <path>.dmg
```

The mounted volume was populated only with `original.txt` and `nested/proof.txt`, using fixed
non-sensitive test strings, then synchronized and cleanly detached. No credentials or user data
are present. Host `apfsck -cw` exited 0 before compression.

Uncompressed size: 268435456 bytes

Uncompressed SHA-256: `6532b126b276a38acecf2248d744f52379c1d2d59fcf03ef30ab084990e1049b`

Compressed SHA-256: `b10953e474c4bb35d6f27e32bd8457079ee7f6a659209c67c39b1f4438f967ea`

The fixture exists to keep the foreign multi-chunk internal-pool rotation regression hermetic.
Generated S.A.K. containers use a different three-slot CIB rotation and cannot prove this path.

`foreign-apple-multicib-17g.bin` is a compact exact-block reconstruction of a genuine
Apple-created 18,043,854,848-byte APFS container with 135 chunks and two CIBs. The source was a
17 GiB `hdiutil` sparse image; its bare `Apple_APFS` partition was read after a clean detach.
The block-map header is `SAKAPFS1`, followed by little-endian image size, block size, record count,
then 59 records of `{uint64 block_index, 4096 exact bytes}`. Unlisted blocks are zero. It contains
only `original.txt` and `nested/proof.txt` with fixed non-sensitive strings.

Block-map SHA-256: `dff5af2c57bd6855e665dd2874eb95c617c0395ec14329f2688440604902e16a`

`foreign-apple-multicib-after-insert.bin` is the same container after the first certified
S.A.K. foreign COW insert (xid 4 -> 5). It has 74 nonzero records. This state is critical: its
new CIB happens to sit at a generated-looking slot, while chunk 3 still owns bitmap block 10900.
The next rotation must remain foreign and must not reuse 10900 even if it appears on the IP free
queue. This exact state exposed both the persistent-classification and all-live-bitmap exclusion
defects during WS3c.

After-insert block-map SHA-256:
`10ab2269b3bf70750e2a08f5a3a578e14f3352ca987d480ce77f77e6588284fe`

`apple-dirmeta-64m.dmg.gz` is a deterministic gzip (`gzip -9 -n`) of a genuine Apple-created
64 MiB raw APFS container, made on the physical cert MacBook (macOS 15.7.9) on 2026-11-16 with:

```text
hdiutil create -size 64m -layout NONE -fs APFS -volname SAKDIRMETA <path>.dmg
```

It holds `root.txt`, `priv/inner/p.txt` and `shared/s.txt` with fixed non-sensitive strings. With
ownership enabled, `priv` is 0700 502:80, `priv/inner` is 0750 503:20, `shared` is 1777 with the
hidden flag and the attribute `com.example.dirtag`, those three carry the time 2020-01-02 03:04:05,
and the volume root carries `com.example.roottag` beside macOS's own root attribute. macOS made
`.fseventsd` when it mounted the volume. Apple `fsck_apfs -n` reported the container OK before
compression.

Uncompressed size: 67108864 bytes

Uncompressed SHA-256: `727ad988b122c678cb9d1471e6e537ff3ef95d13aa164f4c1b39ab9c2689573f`

Compressed SHA-256: `8f1e30200351cf76774855e2a292542efc4feaf2a37959f4a773bab5b3a8695d`

It keeps the in-place directory-metadata regression hermetic: every in-place commit used to
rebuild existing directories as root:wheel 040000 with generated times and no attributes.

`apple-import-64m.dmg.gz` (deterministic `gzip -9 -n`) is a genuine Apple-created 64 MiB raw APFS
container made on the same MacBook the same day (`hdiutil create -size 64m -layout NONE -fs APFS
-volname SAKIMPORT`), holding every form `import-image` carries, all with fixed non-sensitive
strings: `owned.txt` (502:80, 0640, hidden, 2021-02-03 04:05:06), `tagged.txt` (a user attribute
and Finder info), `docs/compressed.txt` (macOS `ditto --hfsCompression`), `docs/sparse.bin` (3 MiB
`mkfile -n` with 20 bytes at 1 MiB), `docs/deep/empty.txt`, `docs/deep/deep.txt` (503:20),
symlinks `link-root` and `docs/deep/link-deep`, the hard-link pair `hard1.txt`/`hard2.txt`, `docs`
(502:20, 0750, `com.example.dirtag`), `docs/deep` (0700), and `com.example.roottag` on the root.
Apple `fsck_apfs -n` reported it OK before compression.

Uncompressed SHA-256: `fa9aab540bddc6aa32b13d512f7a30a8d5c8ae953342320d12ddbcd8d44f702f`

Compressed SHA-256: `cd5cc98209d6b04094de8cf70f80ee2b1441c86b518f25942605e57eb84b2b7e`

`apple-casesens-64m.dmg.gz` (deterministic `gzip -9 -n`) is a genuine Apple "Case-sensitive APFS"
64 MiB container holding `A.txt` and `a.txt`, which import must refuse.

Uncompressed SHA-256: `1f341ed3c5c2c08be6ffdea73479ee2c951db6ad4ecf2f41aa04ef1e36e375b0`

Compressed SHA-256: `a6c83b3aa3fe5baba96714c50beb3820090e7625d30e29c1a742f056942a843f`

`apple-farfq-multicib-17g.bin` is a compact exact-block reconstruction (the `SAKAPFS1` block map
above; 338 records) of a genuine Apple-created 18,253,611,008-byte APFS container (two CIBs), made
on the physical MacBook (macOS 15.7.9) on 2026-11-16 with `hdiutil create -size 17g -layout NONE
-fs APFS -volname SAKFARFQ`. The mounted volume got `original.txt` (`farfq-original` and a
newline), a 400 MiB zero-filled `zeros.bin` (`mkfile`) that was then deleted, and six one-line
`tick<N>.txt` files written a second apart, so its main free queue holds aged runs outside chunk 0.
Apple `fsck_apfs -n` reported it OK. Every grow of it refused before the L7 WS3 fix.

Block-map SHA-256: `135a02ecff61d9d5218be34f06317459a77043dd3768b117a8aa72b723c88321`

Reconstructed image SHA-256: `edb369e00b1d9c6f443e31c3f8acf9f681f831a07e378f7e75ad540df77b9d06`
