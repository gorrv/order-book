#!/bin/sh
# Downloads one day of real exchange data into data/, which git ignores.
#
# The file is Nasdaq's own record of every order added, executed, cancelled and replaced
# on the Nasdaq BX exchange that day, in the TotalView-ITCH 5.0 format. Nasdaq publishes
# these sample days free of charge at https://emi.nasdaq.com/ITCH/
#
# Usage: scripts/download_itch.sh [YYYYMMDD]      (default: 20190730, about 390 MB)
set -eu

day="${1:-20190730}"
name="$day.BX_ITCH_50.gz"
url="https://emi.nasdaq.com/ITCH/Nasdaq%20BX%20ITCH/$name"
dir="$(cd "$(dirname "$0")/.." && pwd)/data"

mkdir -p "$dir"
echo "Downloading $name into $dir"
# -C - resumes a download that was interrupted.
curl --fail --location --continue-at - --output "$dir/$name" "$url"

echo "Checking the file is complete"
gzip -t "$dir/$name"
echo "Done: $dir/$name"
