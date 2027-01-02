#!/usr/bin/env bash
# base's rules (AGENTS.md), checked on every push before the builds:
#   layers   a specification imports the standard library and itself only; any other module imports
#            the standard library, mcpp-index's libraries (mcpplibs.*, nlohmann.*,
#            compat.*), the specifications here and base's own modules: never xlings.* or what is
#            Luban's, the desktop's or ohal's (luban.os, luban.service, xdesk.*, openhal.*);
#            openkal.* in a service's backends and the tests of what only they have, and beside it the
#            environment openkal holds (luban.subos.core, of luban-os/subos), which the subos package's
#            backend is the one user of
#   headers  a C or system header is read only in a binding unit: the platform module
#            (modules/platform/src), a package's unit for one target (modules/subos/src/host, modules/hostdoor-host/src,
#            modules/*/src/{posix,linux,macos,windows}.cpp) or for one processor (modules/*/src/native), a service's backends (modules/*/src/backend),
#            the test kit's system binding (modules/testkit/src/sys); nowhere a preprocessor branch
#   host     calls on the host whose answer differs in an ok image go through mcpplibs.os
#            (tools/check_host_calls.sh, tools/host-calls.tsv)
#   layout   a package says what it is in a README.md, tests excepted; a README has at most 50 lines
#   privacy  nothing identifies a person (no personal paths or emails); `privacy-ok: <why>` for a line
#            that must
set -euo pipefail
cd "$(dirname "$0")/.."
fail=0

own="$(grep -rhoE '^export module [A-Za-z0-9_.]+' --include='*.cppm' --include='*.cpp' . | awk '{print $3}' | tr -d ';' | sort -u)"
while IFS=: read -r file line rest; do
  module="$(sed -E 's/^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+([A-Za-z0-9_.:]+).*/\2/' <<<"$rest")"
  case "$module" in std|std.*|mcpplibs.*|nlohmann.*|compat.*|:*) continue ;; esac
  case "$file:$module" in ./modules/*/src/backend/*:openkal.*|./modules/*/tests/openkal/*:openkal.*) continue ;; esac
  case "$file:$module" in ./modules/subos/src/backend/*:luban.subos.core) continue ;; esac
  grep -qxF "$module" <<<"$own" && continue
  echo "layers: $file:$line imports $module, which is not base's, a specification's or mcpp-index's"; fail=1
done < <(grep -rnE --include='*.cpp' --include='*.cppm' '^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+[A-Za-z0-9_.:]+;' . | grep -v '^\./target/')

# A specification imports the standard library and itself only (specs/<name>: <name>, <name>.*,
# luban.<name>.*).
for d in specs/*/; do
  own="$(basename "$d")"
  while IFS=: read -r file line rest; do
    module="$(sed -E 's/^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+([A-Za-z0-9_.:]+).*/\2/' <<<"$rest")"
    case "$module" in std|std.*|"$own"|"$own".*|luban."$own"|luban."$own".*|:*) continue ;; esac
    echo "layers: $file:$line: the specification $own imports $module (the standard library and itself only)"; fail=1
  done < <(grep -rnE --include='*.cpp' --include='*.cppm' '^[[:space:]]*(export[[:space:]]+)?import[[:space:]]+[A-Za-z0-9_.:]+;' "$d")
done

bind='^\./modules/(platform/src/|subos/src/host/|hostdoor-host/src/|[^/]+/src/(posix|linux|macos|windows)\.cpp:|[^/]+/src/(backend|native)/|testkit/src/sys/)'
hits="$(grep -rnE --include='*.cpp' --include='*.cppm' --include='*.mm' '^[[:space:]]*#[[:space:]]*(include|if|ifdef|ifndef|elif|define)\b' . \
        | grep -v '^\./target/' | grep -vE "$bind" || true)"
if [[ -n "$hits" ]]; then echo "headers: a header or preprocessor branch outside the binding units:"; echo "$hits"; fail=1; fi

while IFS= read -r file; do
  if ! git ls-files --error-unmatch "${file%/mcpp.toml}/README.md" >/dev/null 2>&1; then echo "layout: $file: a package without a README.md that says what it is"; fail=1; fi
done < <(git ls-files '*/mcpp.toml' | grep -v '/tests/')
while IFS= read -r file; do
  if (( $(wc -l < "$file") > 50 )); then echo "layout: $file has more than 50 lines"; fail=1; fi
done < <(git ls-files 'README.md' '*/README.md')

allowed_home='([a-z]|user|runner|xlings|you|alice|bob|carol|hm|me|demo|dev|example|vagrant|root|someone|USER|xtest|builder|ubuntu|ci|test|admin|<[^>]*>|\$[A-Za-z_{(]+)'
pat="(?<![A-Za-z0-9_./-])/home/(?!${allowed_home}/)[a-z][a-z0-9_-]*/|(?<![A-Za-z0-9_.-])/Users/(?!${allowed_home}/|Shared/)[A-Za-z][A-Za-z0-9_-]*/|[A-Za-z0-9._%+-]+@(gmail|qq|163|126|outlook|hotmail|yahoo|foxmail|icloud)\\.com"
hits="$(git ls-files -z | xargs -0 grep -nIP -- "$pat" 2>/dev/null | grep -v 'privacy-ok:' | grep -v '^tools/lint.sh:' || true)"
if [[ -n "$hits" ]]; then echo "privacy: these lines identify a person:"; echo "$hits"; fail=1; fi

bash tools/lint_tools_provenance.sh || fail=1
python3 -I tools/windows_header_hygiene.py || fail=1
bash tools/check_host_calls.sh || fail=1

[[ $fail == 0 ]] && echo "lint: PASS (layers, headers, layout, privacy, the tools' provenance, the host calls)"
exit $fail
