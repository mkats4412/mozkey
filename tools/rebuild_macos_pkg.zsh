#!/bin/zsh
# Rebuild installable macOS Mozc.pkg (with optional zenz_scorer tests & open).

set -euo pipefail

repo_root="${0:A:h:h}"
src_dir="$repo_root/src"

run_tests=0
open_pkg=0

for arg in "$@"; do
  case "$arg" in
    --test)
      run_tests=1
      ;;
    --install|--open)
      open_pkg=1
      ;;
    -h|--help)
      cat << 'EOF'
Usage: ./tools/rebuild_macos_pkg.zsh [--test] [--install]

Options:
  --test     Run //zenz_scorer:all unit tests before building Mozc.pkg
  --install  Open bazel-bin/mac/Mozc.pkg after a successful build
EOF
      exit 0
      ;;
    *)
      print -u2 -- "Unknown option: $arg"
      exit 2
      ;;
  esac
done

if ! command -v bazelisk >/dev/null 2>&1; then
  print -u2 -- "ERROR: bazelisk is not installed. Run: brew install bazelisk"
  exit 1
fi

bazel_flags=()
dev_dir="$(xcode-select -p 2>/dev/null || true)"
if [[ -n "$dev_dir" && "$dev_dir" != /Applications/* ]]; then
  bazel_flags+=(--repo_env=BAZEL_ALLOW_NON_APPLICATIONS_XCODE=1)
fi

cd "$src_dir"

if [[ ! -d "$src_dir/third_party/qt" ]]; then
  print -- "[rebuild] third_party/qt not found; running update_deps.py and build_qt.py..."
  python3 build_tools/update_deps.py
  python3 build_tools/build_qt.py --release --confirm_license
fi

if [[ "$run_tests" -eq 1 ]]; then
  print -- "[rebuild] Running //zenz_scorer:all tests..."
  bazelisk test "${bazel_flags[@]}" //zenz_scorer:all
fi

print -- "[rebuild] Building //mac:package..."
bazelisk build "${bazel_flags[@]}" //mac:package \
  --config=release_build \
  --config=oss_macos \
  --define=MOZKEY_INSTALLABLE=1

pkg_path="$src_dir/bazel-bin/mac/Mozc.pkg"
print -- "[rebuild] Built: $pkg_path"

if [[ "$open_pkg" -eq 1 ]]; then
  open "$pkg_path"
fi
