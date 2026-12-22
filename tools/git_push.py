#!/usr/bin/env python3
"""Push a branch and report the ref advertised by the remote."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from urllib.parse import quote, quote_plus


ASKPASS = """#!/bin/sh
case "$1" in
    Username*) printf '%s\\n' x-access-token ;;
    Password*) printf '%s\\n' "$ME1_GIT_PUSH_TOKEN" ;;
    *) exit 1 ;;
esac
"""


def redact(output, token):
    encoded = {quote(token, safe=""), quote_plus(token, safe="")}
    forms = encoded | {token}
    forms.update(re.sub(r"%[0-9A-F]{2}", lambda match: match[0].lower(), value)
                 for value in encoded)
    pattern = b"|".join(re.escape(value.encode("utf-8"))
                        for value in sorted(forms, key=len, reverse=True))
    return re.sub(pattern, b"[REDACTED]", output).decode("utf-8", errors="replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True, type=Path)
    parser.add_argument("--branch", required=True)
    parser.add_argument("--remote", default="origin")
    parser.add_argument("--token-file", type=Path,
                        default=Path(os.environ.get("GIT_TOKEN_FILE", "token.txt")))
    args = parser.parse_args()

    try:
        token = args.token_file.read_text(encoding="utf-8-sig").strip()
    except (OSError, UnicodeError) as error:
        parser.exit(1, f"Could not read token file ({type(error).__name__}).\n")
    if not token:
        parser.exit(1, "Token file is empty.\n")

    ref = f"refs/heads/{args.branch}"
    git = ["git", "-C", str(args.repo), "-c", "credential.helper="]
    with tempfile.TemporaryDirectory(prefix="me1-git-askpass-") as directory:
        askpass = Path(directory) / "askpass.sh"
        askpass.write_bytes(ASKPASS.encode("ascii"))
        askpass.chmod(0o700)
        env = dict(os.environ, GIT_ASKPASS=askpass.as_posix(),
                   GIT_TERMINAL_PROMPT="0", ME1_GIT_PUSH_TOKEN=token, LC_ALL="C")
        for command in (["push", args.remote, args.branch],
                        ["ls-remote", args.remote, ref]):
            try:
                result = subprocess.run(git + command, env=env, capture_output=True)
            except OSError as error:
                parser.exit(1, f"Could not run Git ({type(error).__name__}).\n")
            if result.returncode:
                sys.stdout.write(redact(result.stdout, token))
                sys.stderr.write(redact(result.stderr, token))
                return result.returncode

    for line in result.stdout.splitlines():
        oid, _, advertised_ref = line.partition(b"\t")
        if advertised_ref == ref.encode("utf-8") and re.fullmatch(
            rb"[0-9a-f]{40}|[0-9a-f]{64}", oid
        ):
            print(f"{args.remote}/{args.branch} {oid.decode('ascii')}")
            return 0
    sys.stderr.write("Git did not advertise the requested branch.\n")
    return 1


if __name__ == "__main__":
    sys.exit(main())
