"""The recordings that the board sent to the kitchen Worker: list them and bring them here.

The Worker's zone only answers HTTP/2 clients, so this asks with curl. The
token goes to curl on its standard input, never on the command line, where
other programs on the computer could read it.
"""

from __future__ import annotations

import os
import re
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path

import kdr

ROW = re.compile(r"r ([0-9a-f]{16}) (\d{1,7}) (\d{4})-(\d\d)-(\d\d)T(\d\d):(\d\d):(\d\d)Z")
TOKEN = re.compile(r"[A-Za-z0-9._~+/=-]{8,200}")
MAX_BYTES = 100_000  # the Worker keeps nothing larger


@dataclass
class Remote:
    id: str
    size: int
    name: str  # the file's name here: when it came in, and the start of its id


def settings(env_file: Path | None) -> tuple[str, str]:
    """KITCHEN_URL and KITCHEN_TOKEN, from a KEY=value file or from the environment."""
    values = dict(os.environ)
    if env_file:
        for line in env_file.expanduser().read_text().splitlines():
            key, sep, value = line.strip().partition("=")
            if sep and not key.startswith("#"):
                values[key.strip()] = value.strip().strip("\"'")
    url = values.get("KITCHEN_URL", "").rstrip("/")
    token = values.get("KITCHEN_TOKEN", "")
    if not re.fullmatch(r"https://[A-Za-z0-9.-]+(:\d+)?", url):
        raise ValueError("KITCHEN_URL must be https://<host>, with no path")
    if not TOKEN.fullmatch(token):
        raise ValueError("KITCHEN_TOKEN is missing or has characters a token cannot have")
    return url, token


def parse_list(text: str) -> list[Remote]:
    """The Worker's answer to GET /recordings. Lines that are not a recording are an error."""
    lines = text.split("\n")
    if lines[:1] != ["kitchen 1 recordings"] or lines[-2:] != ["end", ""]:
        raise ValueError("this is not a list of recordings")
    found = []
    for line in lines[1:-2]:
        m = ROW.fullmatch(line)
        if not m:
            raise ValueError("a line of the list is not a recording")
        rec_id, size = m.group(1), int(m.group(2))
        stamp = "".join(m.group(3, 4, 5)) + "-" + "".join(m.group(6, 7, 8))
        found.append(Remote(rec_id, size, f"rec-{stamp}-{rec_id[:8]}.kdr"))
    return found


def _get(url: str, token: str, to: Path) -> int:
    """GET url into the file `to`. Returns the HTTP status."""
    done = subprocess.run(
        ["curl", "--silent", "--show-error", "--http2", "--proto", "=https", "--max-time", "60",
         "--max-filesize", str(MAX_BYTES), "--config", "-", "--output", str(to),
         "--write-out", "%{http_code}", url],
        input=f'header = "X-Robot-Token: {token}"\n', capture_output=True, text=True, check=False)
    if done.returncode != 0:
        raise OSError(f"curl failed: {done.stderr.strip() or done.returncode}")
    return int(done.stdout)


def fetch(url: str, token: str, out: Path) -> tuple[list[Path], int]:
    """Brings the recordings that are not in `out` yet. Returns the new files and how many were already here."""
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        part = Path(tmp) / "part"
        status = _get(f"{url}/recordings", token, part)
        if status != 200:
            raise OSError(f"the Worker answered {status} to /recordings")
        remotes = parse_list(part.read_text(encoding="ascii"))
        new, old = [], 0
        for remote in remotes:
            target = out / remote.name
            if target.exists():
                old += 1
                continue
            status = _get(f"{url}/recordings/{remote.id}", token, part)
            if status != 200 or part.stat().st_size != remote.size:
                raise OSError(f"recording {remote.id}: status {status}, or not the size the list says")
            kdr.read(part)  # a file that cannot be read is not kept
            part.replace(target)
            new.append(target)
    return new, old
