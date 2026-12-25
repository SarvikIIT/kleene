#!/usr/bin/env bash
# environment.sh: prints the machine and the versions as '#' lines, for the head of a CSV file.
echo "# date: $(date +%F)"
echo "# cpu: $(lscpu | sed -n 's/^Model name: *//p')"
echo "# kernel: $(uname -r)"
echo "# compiler: $(g++ --version | head -1), Release (-O2)"
echo "# re2: $(dpkg-query -W -f='${Version}' libre2-dev 2>/dev/null), pcre2: $(pkg-config --modversion libpcre2-8)"
echo "# note: measured inside WSL2, so compare the engines with each other, not with other machines"
