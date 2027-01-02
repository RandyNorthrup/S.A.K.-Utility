#!/usr/bin/env python3
# Copyright (c) 2026 Randy Northrup. All rights reserved.
# SPDX-License-Identifier: AGPL-3.0-or-later

"""Vendor the models.dev catalog that S.A.K.'s model vendor rows read prices and facts from.

models.dev (MIT, https://github.com/anomalyco/models.dev) publishes one JSON document with every
provider's models, their per-million-token prices, windows, output limits and capability flags.
S.A.K. keeps a filtered copy in vendor/models-dev/snapshot.json, compiled into the executable;
nothing fetches it at run time (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.5). This is a port of
prior research's provider-catalog sync (MIT, same owner), narrowed to what S.A.K. reads.

Which providers are kept is not listed here: it is every "catalogue" a row of
resources/ai/model_vendors.json names, so the rows and the snapshot cannot drift apart. Which
models are kept: those whose output is exactly text and whose input includes text (S.A.K. sends a
text turn, with images and PDFs only where the model's facts allow). Which fields: the tool-call
flag, the reasoning options (effort levels, the thinking toggle), the modalities, the limits and
the cost. Everything else stays in the download.

The "latest stable" dependency rule (AGENTS.md) applies: refresh with a new download, pin its
SHA-256, and land it with the same proof as any change.

Usage:
    python scripts/sync_models_dev_snapshot.py --fetch <out-file>
        download https://models.dev/api.json (capped at 32 MiB) to <out-file> and print its
        SHA-256; writes nothing in the tree (review it, then --sync with that digest)
    python scripts/sync_models_dev_snapshot.py --sync --from <api.json> --date YYYY-MM-DD
            --sha256 <hex>
        verify the download against the pinned digest, filter it, and write
        vendor/models-dev/snapshot.json and vendor/models-dev/VENDOR.json
    python scripts/sync_models_dev_snapshot.py --check
        verify the vendored files against VENDOR.json (hashes and shape)

Exit code 0 = done, 1 = refused (the reason is printed).
"""

import argparse
import datetime
import hashlib
import json
import re
import sys
import urllib.request
from pathlib import Path

SOURCE = "https://models.dev/api.json"
UPSTREAM = "https://github.com/anomalyco/models.dev"
LICENSE_NAME = "MIT"
REPO = Path(__file__).resolve().parent.parent
VENDOR_DIR = REPO / "vendor" / "models-dev"
ROWS_PATH = REPO / "resources" / "ai" / "model_vendors.json"
SNAPSHOT_NAME = "snapshot.json"
LICENSE_FILE = "LICENSE"
MANIFEST_NAME = "VENDOR.json"
FORMAT_VERSION = 1
FETCH_TIMEOUT_S = 60
MAX_DOWNLOAD_BYTES = 32 * 1024 * 1024
MAX_SNAPSHOT_BYTES = 2 * 1024 * 1024
HEX_DIGEST = re.compile(r"^[0-9a-f]{64}$")
MODEL_FIELDS = ("tool_call", "reasoning_options", "modalities", "limit", "cost")
COST_FIELDS = ("input", "output", "cache_read", "cache_write", "reasoning", "tiers")


class Refused(Exception):
    """A download or vendored file that must not be used."""


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def catalogue_providers():
    """Every models.dev provider a vendor row names, sorted."""
    rows = json.loads(ROWS_PATH.read_text(encoding="utf-8"))
    names = {row["catalogue"] for row in rows["vendors"] if row.get("catalogue")}
    if not names:
        raise Refused('No vendor row in %s names a "catalogue"' % ROWS_PATH)
    return sorted(names)


def keeps(model):
    modalities = model.get("modalities") or {}
    return modalities.get("output") == ["text"] and "text" in (modalities.get("input") or [])


def filtered_model(model):
    kept = {field: model[field] for field in MODEL_FIELDS if field in model}
    if "cost" in kept:
        kept["cost"] = {key: value for key, value in kept["cost"].items() if key in COST_FIELDS}
    if not isinstance(kept.get("tool_call"), bool):
        raise Refused("A model without a tool_call flag: %s" % model.get("id"))
    return kept


def filter_download(api, providers):
    if not isinstance(api, dict) or not api:
        raise Refused("The download is empty or not an object (partial data?)")
    out = {}
    for provider in providers:
        section = api.get(provider)
        if not isinstance(section, dict) or not isinstance(section.get("models"), dict):
            raise Refused("The download has no provider %r (ids: %s)" % (provider, sorted(api)))
        models = {mid: filtered_model(m) for mid, m in sorted(section["models"].items())
                  if isinstance(m, dict) and keeps(m)}
        if not models:
            raise Refused("Provider %r keeps no model (partial data?)" % provider)
        out[provider] = {"models": models}
    return out


def fetch(out_file):
    request = urllib.request.Request(SOURCE, headers={"User-Agent": "sak-utility-catalogue-sync"})
    with urllib.request.urlopen(request, timeout=FETCH_TIMEOUT_S) as response:
        data = response.read(MAX_DOWNLOAD_BYTES + 1)
    if len(data) > MAX_DOWNLOAD_BYTES:
        raise Refused("The download is over %d bytes" % MAX_DOWNLOAD_BYTES)
    json.loads(data)
    Path(out_file).write_bytes(data)
    print("%s %d bytes, sha256 %s" % (out_file, len(data), sha256(data)))


def encode(document):
    return (json.dumps(document, indent=1, sort_keys=True, ensure_ascii=True) + "\n").encode(
        "ascii")


def sync(from_file, date, digest):
    if not HEX_DIGEST.match(digest or ""):
        raise Refused("A 64-character lower-case hex SHA-256 is required")
    datetime.date.fromisoformat(date)
    data = Path(from_file).read_bytes()
    if len(data) > MAX_DOWNLOAD_BYTES:
        raise Refused("The download is over %d bytes" % MAX_DOWNLOAD_BYTES)
    if sha256(data) != digest:
        raise Refused("SHA-256 mismatch: pinned %s, download %s" % (digest, sha256(data)))
    providers = catalogue_providers()
    snapshot = {"format_version": FORMAT_VERSION, "source": SOURCE, "fetched": date,
                "providers": filter_download(json.loads(data), providers)}
    snapshot_bytes = encode(snapshot)
    if len(snapshot_bytes) > MAX_SNAPSHOT_BYTES:
        raise Refused("The snapshot is %d bytes, over %d" % (len(snapshot_bytes),
                                                            MAX_SNAPSHOT_BYTES))
    license_bytes = (VENDOR_DIR / LICENSE_FILE).read_bytes()
    VENDOR_DIR.mkdir(parents=True, exist_ok=True)
    (VENDOR_DIR / SNAPSHOT_NAME).write_bytes(snapshot_bytes)
    manifest = {"source": SOURCE, "upstream": UPSTREAM, "license": LICENSE_NAME,
                "fetched": date, "download_sha256": digest, "download_bytes": len(data),
                "providers": providers,
                "kept": "every model whose output is exactly text and whose input includes text; "
                        "fields " + ", ".join(MODEL_FIELDS) + " (cost: " +
                        ", ".join(COST_FIELDS) + ")",
                "files": [{"path": LICENSE_FILE, "sha256": sha256(license_bytes)},
                          {"path": SNAPSHOT_NAME, "sha256": sha256(snapshot_bytes)}]}
    (VENDOR_DIR / MANIFEST_NAME).write_bytes(encode(manifest))
    print("wrote %s (%d bytes, %d providers)" % (SNAPSHOT_NAME, len(snapshot_bytes),
                                                len(providers)))


def check():
    manifest = json.loads((VENDOR_DIR / MANIFEST_NAME).read_text(encoding="ascii"))
    for entry in manifest["files"]:
        actual = sha256((VENDOR_DIR / entry["path"]).read_bytes())
        if actual != entry["sha256"]:
            raise Refused("%s: sha256 %s, VENDOR.json pins %s" % (entry["path"], actual,
                                                                  entry["sha256"]))
    snapshot = json.loads((VENDOR_DIR / SNAPSHOT_NAME).read_text(encoding="ascii"))
    if snapshot.get("format_version") != FORMAT_VERSION:
        raise Refused("The snapshot's format_version is not %d" % FORMAT_VERSION)
    if sorted(snapshot["providers"]) != catalogue_providers():
        raise Refused("The snapshot's providers are not the ones the vendor rows name")
    print("vendor/models-dev matches VENDOR.json")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--fetch", metavar="OUT_FILE")
    mode.add_argument("--sync", action="store_true")
    mode.add_argument("--check", action="store_true")
    parser.add_argument("--from", dest="from_file")
    parser.add_argument("--date")
    parser.add_argument("--sha256")
    args = parser.parse_args()
    try:
        if args.fetch:
            fetch(args.fetch)
        elif args.sync:
            sync(args.from_file, args.date, args.sha256)
        else:
            check()
    except (Refused, OSError, ValueError, KeyError) as error:
        print("REFUSED: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
