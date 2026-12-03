#!/bin/sh
# Downloads the toml-test suite data used by the tests.
set -e
cd "$(dirname "$0")"
REV=96fd088448ec0f4d9f061c730ed7854399c46faf  # 2026-10-27, TOML 1.0 and 1.1
if [ ! -d toml-test ]; then
  mkdir toml-test
  cd toml-test
  git init -q
  # Keep the test inputs byte-for-byte (no CRLF conversion on Windows).
  git config core.autocrlf false
  git fetch -q --depth 1 https://github.com/toml-lang/toml-test.git "$REV"
  git -c advice.detachedHead=false checkout -q FETCH_HEAD
fi
