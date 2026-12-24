#!/bin/bash
# send.sh <run_name> [commit]: from Git Bash in the worktree (git does not work from WSL there). Sends pl/ at the commit
# (default HEAD) to build02:/pub/scratch/msears/<run_name> through WSL's ssh and launches build.sh there, detached under
# krenew. FREQS_MHZ, JOBS, PLACE_DIRECTIVE pass through. From full_card/send.sh. Meow.
set -euo pipefail
export MSYS_NO_PATHCONV=1
name=$1 rev=$(git rev-parse "${2:-HEAD}") host=${BUILD_HOST:-build02}
remote=/pub/scratch/msears/$name
pass=""
for var in FREQS_MHZ JOBS PLACE_DIRECTIVE; do [ -n "${!var:-}" ] && pass="$pass $var='${!var}'"; done
git -c core.autocrlf=false archive --format=tar "$rev" pl | wsl -e bash -c \
    "timeout 300 ssh -o BatchMode=yes $host 'test ! -e $remote && mkdir -p $remote && cd $remote && tar xf - && echo $rev > source_rev'"
wsl -e bash -c "timeout 60 ssh -o BatchMode=yes $host 'bash -s'" <<REMOTE
cp \${KRB5CCNAME#FILE:} /tmp/krb5cc_$name
cd $remote
env KRB5CCNAME=FILE:/tmp/krb5cc_$name HOME=$remote OUT=$remote/build $pass setsid nohup krenew -K 30 -- \
    bash pl/synth/u55c_card/build.sh > build.log 2>&1 < /dev/null &
sleep 1; echo "launched $name ($rev)"
REMOTE
