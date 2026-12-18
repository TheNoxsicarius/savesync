#!/usr/bin/env bash
# Turns this folder into a git repository and publishes it to GitHub.
#
#   tools/publish.sh [repo-name] [--public|--private] [--skip-tests]
#
# With the GitHub CLI (`gh`) installed and logged in, it creates the repository and pushes.
# Without it, it prepares everything and prints the three commands to finish by hand.
set -euo pipefail
cd "$(dirname "$0")/.."

NAME="savesync"; VIS=""; SKIP=0
usage() { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 0; }
for a in "$@"; do
  case "$a" in
    --public) VIS=public ;;
    --private) VIS=private ;;
    --skip-tests) SKIP=1 ;;
    -h|--help) usage ;;
    -*) echo "unknown option: $a" >&2; exit 2 ;;
    *) NAME="$a" ;;
  esac
done
die() { echo "ERROR: $*" >&2; exit 1; }

command -v git >/dev/null || die "git isn't installed (https://git-scm.com/downloads)"
if ! git config user.name >/dev/null || ! git config user.email >/dev/null; then
  die "git doesn't know who you are yet. Run these two commands with your own details, then run this script again:
  git config --global user.name  \"Your Name\"
  git config --global user.email \"you@example.com\""
fi

if [ $SKIP -eq 0 ]; then
  if command -v gcc >/dev/null && command -v python3 >/dev/null; then
    echo "Running the tests first (about 30 seconds)..."
    ./run_all_tests.sh >/tmp/savesync-tests.log 2>&1 || { tail -20 /tmp/savesync-tests.log; die "tests failed, so nothing was published (see above; --skip-tests overrides)"; }
    echo "All tests passed."
  else
    echo "Skipping tests: they need gcc and python3 (GitHub will run them for you after you push)."
  fi
fi

if [ ! -d .git ]; then
  git init -q
  git symbolic-ref HEAD refs/heads/main      # works on every git version
fi
git add -A
if git diff --cached --quiet; then
  echo "Nothing new to commit."
else
  git commit -q -m "Initial commit: SaveSync 0.1.0"
fi
echo "Repository ready: $(git ls-files | wc -l | tr -d ' ') files tracked."

if command -v gh >/dev/null && gh auth status >/dev/null 2>&1; then
  if [ -z "$VIS" ]; then
    read -r -p "Make the GitHub repository public? [y/N] " yn
    case "$yn" in [Yy]*) VIS=public ;; *) VIS=private ;; esac
  fi
  gh repo create "$NAME" "--$VIS" --source=. --remote=origin --push \
     --description "Sync Nintendo Switch save files between your own consoles (homebrew)"
  echo "Done: your repository is on GitHub. Its Actions tab will run the tests."
else
  cat <<MSG

Your repository is ready on this computer. To put it on GitHub:

  1. Create an EMPTY repository (do not add a README, license or .gitignore) at:
       https://github.com/new          (name it: $NAME)
  2. Then run these two commands, replacing YOUR-NAME with your GitHub username:
       git remote add origin https://github.com/YOUR-NAME/$NAME.git
       git push -u origin main

(Install the GitHub CLI, https://cli.github.com, and run 'gh auth login' to make this script do all of it.)
MSG
fi
