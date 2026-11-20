set -x
id; uname -m; . /etc/os-release; echo "$PRETTY_NAME"; pwd; nproc; uptime
df -h . | tail -1
command -v git curl python3 pip3 xz tar gcc make
python3 --version
python3 -c 'import PIL; from PIL import features; print("PIL", PIL.__version__, "raqm", features.check("raqm"))' || true
python3 -m pip --version || true
python3 -m venv --help >/dev/null 2>&1 && echo venv-ok
curl -sS -o /dev/null -w 'jieli pkgman %{http_code} %{time_total}s\n' --max-time 20 -I https://pkgman.jieliapp.com/s/linux-toolchain
curl -sS -o /dev/null -w 'gitee %{http_code} %{time_total}s\n' --max-time 20 https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK
curl -sS -o /dev/null -w 'github %{http_code} %{time_total}s\n' --max-time 20 https://github.com
