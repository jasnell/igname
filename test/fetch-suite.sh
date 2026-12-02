#!/bin/sh
# Downloads the YAML test suite data used by the tests.
set -e
cd "$(dirname "$0")"
REV=data-2022-01-17
if [ ! -d yaml-test-suite ]; then
  # Keep the test inputs byte-for-byte (no CRLF conversion on Windows).
  git -c core.autocrlf=false clone --depth 1 --branch "$REV" \
    https://github.com/yaml/yaml-test-suite.git yaml-test-suite
fi
