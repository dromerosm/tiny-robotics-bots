# AGENTS.md

Rules for any agent (Claude Code, Codex, others) that works in this repo. People can follow them too. The full guide is in [CONTRIBUTING.md](CONTRIBUTING.md).

## Before every commit

1. **Format the C code.** CI checks every tracked `.c` and `.h` file with `clang-format` 18.1.8 and our `.clang-format`. One badly formatted line fails the check, and then no evo is built or tested. Use exactly this version; other versions format some lines differently.
   ```bash
   pip install clang-format==18.1.8   # once, in a venv if you like
   scripts/format.sh                  # formats the files
   scripts/format.sh --check          # must print "format: ok"
   ```
   If the result is hard to read (for example, a long comment at the end of a line gets wrapped), move the comment to its own line above the code, then run the check again.
2. **Run the host tests:** `scripts/test-host.sh`.
3. **Build what you changed:** `scripts/build.sh <device>/<evo>`. If you changed a shared component, build every evo that uses it.

## Getting a change into `main`

You cannot push to `main`. Nobody can, not even the owner. Every change goes through a pull request:

1. Work on a branch, and pass the three checks above.
2. Push the branch and open a pull request: `gh pr create --fill`.
3. CI runs on the pull request. `Format, host tests, pins` and `Run in esp-emu` must pass.
4. Merge it: `gh pr merge --squash --delete-branch`. Do this only after the owner says yes.

Release tags (`v*`) cannot be moved or deleted once they are pushed. Check the commit before you tag it.

## Never commit

- Real home details: LAN IP addresses, Wi-Fi names, room or plug names, Cloudflare account or resource ids. This repo is public. Use placeholders, and keep real values in ignored files such as `wifi.env` or `wrangler.local.jsonc`.
- Secrets, tokens and keys.
- Build output (`build/`, `out/`, `.work/`).
