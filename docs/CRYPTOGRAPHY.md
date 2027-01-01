# Cryptography

Every cryptographic algorithm S.A.K. Utility uses, where it is, and why the old ones are still there. The
[threat model](SECURITY_THREAT_MODEL.md) says what is protected and from whom.

Rules for new code:

- Use what Windows CNG (`bcrypt.lib`), Windows Schannel and Qt already provide. Do not write a cipher, a hash or a
  signature check when one of them has it.
- New protection uses at least AES-256, SHA-256, RSA with 2048 bits, or Ed25519.
- Something encrypted is also authenticated: decryption checks a tag first and refuses on a mismatch.
- Random values that protect something come from the operating system's generator.
- MD5 and SHA-1 are never the reason to trust something new. A row in [Old algorithms](#old-algorithms) is needed for
  every place they are still accepted.

Change this file in the same commit as the code it describes.

## Encrypting data

| Used for | Algorithms | Code |
|---|---|---|
| Encrypted backups, one file at a time | AES-256-CBC, then HMAC-SHA256 over the salt, the IV and the encrypted bytes. The keys come from the password through PBKDF2-HMAC-SHA256 with 100,000 rounds and a random 32-byte salt | `src/core/encryption.cpp`, `src/core/backup_file_codec.cpp` |
| The vault for AI keys and sign-ins, when its optional passphrase is on | The same construction, with 600,000 rounds. The passphrase needs at least 12 characters | `src/ai/ai_model_credential_store.cpp` |
| The saved state for resuming an AI workflow | Windows data protection (DPAPI) for the signed-in account. The same call reads the key file of version 0.9.3 once, to move it into the vault | `src/ai/ai_credential_store.cpp` |
| Reading and writing Mac disks encrypted with FileVault | What Apple's format requires: PBKDF2-HMAC-SHA256, AES key wrap (RFC 3394) and AES-XTS with 128-bit keys | `src/core/apfs_crypto.cpp` |

What you should know about them:

- **The vault has no passphrase by default.** Its keys are then stored as they are, and the settings say so. That is a
  decision, so a technician's drive works on any PC. Turn the passphrase on if the drive can get lost.
- **An encrypted backup hides what is in the files, not their names.** File names, folders and sizes stay visible. The
  wizard says this where you choose encryption.
- **The backup format does not record its algorithms.** They cannot be changed for an existing backup. A second format
  that records them and uses more rounds is planned
  ([#111](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/111)).
- **There is no recovery** for a forgotten password or passphrase.

AES-XTS is put together in `apfs_crypto.cpp` from the AES block cipher of Windows CNG, and the key wrap is written
there too, because this is how the Mac format is defined. Both are checked against published test values
(`apfsCrypto_matchesPublishedVectors` in `tests/unit/test_partition_manager_core.cpp`).

## Checking who made something

| Used for | Algorithms | Code |
|---|---|---|
| Downloads in the image library whose makers sign them | OpenPGP version 4 signatures: RSA with at least 2048 bits, or Ed25519, over SHA-256, SHA-384 or SHA-512. The makers' keys are built into the program | `src/core/openpgp_verify.cpp`, `openpgp_packets.cpp`, `rsa_signature.cpp`, `src/core/image_catalog.cpp` |
| The program's own files, before anything starts as administrator | SHA-256 from a list built into the program, or the same Authenticode signer | `src/core/program_integrity.cpp` |
| Chocolatey's program files | Authenticode through Windows | `src/core/chocolatey_manager.cpp` |
| Sign-in with ChatGPT | ID tokens with RS256 only, checked against the issuer's published keys. PKCE with SHA-256 for the sign-in itself | `src/ai/ai_id_token.cpp`, `src/ai/ai_chatgpt_sign_in.cpp` |
| Requests to Amazon Bedrock | AWS Signature Version 4 (HMAC-SHA256) | `src/ai/ai_aws_sigv4.cpp` |

RSA is done by Windows CNG. Ed25519 is done by [Monocypher](../THIRD_PARTY_LICENSES.md), since Windows has no function
for it on every supported version. A signature over a file that uses SHA-1 or MD5 is refused.

S.A.K.'s own releases are signed with Authenticode: [SECURITY.md](../SECURITY.md#check-your-download) shows how to check
them.

## Network connections

- Connections use TLS 1.2 or later. AI requests (`src/ai/ai_model_transport.cpp`) and the shared transfer code
  (`src/core/network_transfer_runner.cpp`) set it themselves; Windows Schannel picks the cipher suite and prefers
  ephemeral keys, so a key that leaks later does not open old traffic.
- The certificate is always checked. No code path turns the check off or ignores its errors. aria2, the download tool,
  runs with `--check-certificate=true`.
- A redirect from HTTPS to HTTP is refused by all of S.A.K.'s own network code. aria2 has no such switch, so for the
  downloads it makes, the checksum decides whether the file is kept.
- Plain HTTP is used in these cases only:
  - Microsoft's server for Windows update files, which has no HTTPS for them. Each file must match a SHA-256 that came
    over HTTPS. If one file in the set has none, nothing is downloaded (`src/core/uup_dump_api.cpp`,
    `src/core/uup_iso_builder.cpp`).
  - An AI server on this PC, or one on your network after you confirm that the connection is not encrypted.
  - An MCP server on this PC.
  - Pictures in an email, when you turn on **Images** and the email itself names an `http` address.

## Random numbers

Salts, IVs, pipe names, sign-in states and session tokens come from Windows (`BCryptGenRandom`, or
`QRandomGenerator::system()`, which uses it). `std::mt19937` and `QRandomGenerator::global()` appear only where
nothing depends on the value being secret: benchmark and stress-test data, the choice of blocks to read back after
writing a drive, and the separator lines in exported emails.

## Old algorithms

SHA-1 and MD5 can no longer prove where a file comes from: two different files with the same value can be made on
purpose. S.A.K. still accepts them in the cases below, because the maker of the file publishes nothing better.

| Where | Algorithm | The risk | What limits it |
|---|---|---|---|
| ShredOS and ChromeOS Flex in the image library (`resources/image_catalog/catalog.json`) | SHA-1 | A bad file with the right checksum | The file and its checksum both come over HTTPS from the maker, so TLS says who sent them. The checksum only finds damage on the way |
| Dr.Web LiveDisk in the image library (`resources/image_catalog/catalog.json`) | MD5 | The same | The same |
| Chocolatey packages that declare an MD5 or SHA-1 checksum for their installer (`src/core/package_internalization_engine.cpp`) | MD5, SHA-1 | The same | The installer is fetched over HTTPS only. A package with no checksum is refused, and a wrong one always stops the install |
| Key numbers (fingerprints) of OpenPGP version 4 keys (`src/core/openpgp_packets.cpp`) | SHA-1 | A second key with the same number | The standard defines them this way. They only look up a key that is already built into the program |

These uses are not about security, so the age of the algorithm does not matter:

- checksums you ask for yourself, such as MD5 in a file's Properties or in a duplicate search
  (`src/gui/file_explorer_properties_dialog.cpp`, `src/core/file_hash.cpp`)
- the name of the work folder for a Windows ISO (MD5, `src/core/uup_iso_builder.cpp`)
- a mark that tells whether a saved workflow changed (SHA-1, `src/flow/flow_store.cpp`)

## Changing an algorithm

- **Keys and passwords** can be replaced in the program's settings at any time, without a new version.
- **TLS versions and ciphers** follow Windows: when Windows turns one off, S.A.K. stops using it.
- **Checks on downloads** name their algorithm for each file, so a maker that moves to a better one needs only a new
  line in the catalog.
- **The vault** records a version in its header. **Backups** will do so with format 2
  ([#111](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/111)).
