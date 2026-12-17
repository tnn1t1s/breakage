#!/usr/bin/env python3
"""Run one build script as a cue job on a linux/amd64 machine (Medios starts one for the queue when none is up), then
collect its files. Stdlib only.

  cue_run.py SCRIPT.sh [--serve DIR] [--fetch NAME ...] [--out DIR] [--cpus 4] [--mem 8192] [--timeout 3600]

This Mac serves DIR over the tailnet while the job runs (the job reads $SERVE_URL/<file>), and takes the files named
with --fetch back: the job uploads each one from its working directory when the script ends, whether it succeeded or
not. The job's stdout ends up in OUT/stdout and the job document in OUT/job.json.
"""
import argparse, base64, gzip, http.server, json, os, pathlib, shutil, subprocess, sys, threading, time, urllib.error, urllib.request, uuid

p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('script', type=pathlib.Path)
p.add_argument('--serve', type=pathlib.Path)
p.add_argument('--fetch', nargs='*', default=[])
p.add_argument('--out', type=pathlib.Path, default=pathlib.Path('build-out'))
p.add_argument('--cpus', type=float, default=4.)
p.add_argument('--mem', type=float, default=8192.)
p.add_argument('--timeout', type=int, default=3600)
p.add_argument('--wait', type=int, default=int(os.environ.get('CUE_WAIT', 3600)),
               help='seconds the job may wait in the queue for a machine (env CUE_WAIT)')
p.add_argument('--cue', default='http://100.125.226.53:12321')
p.add_argument('--image', default='buildpack-deps:bookworm')
p.add_argument('--submitter', default='operator:tnn1t1s')
a = p.parse_args()
a.out.mkdir(parents=True, exist_ok=True)
job_id = 'fm1-build-' + uuid.uuid4().hex[:10]


def tailnet_ip():
    for exe in ('tailscale', '/Applications/Tailscale.app/Contents/MacOS/Tailscale'):
        try:
            return subprocess.run([exe, 'ip', '-4'], capture_output=True, text=True, check=True).stdout.split()[0]
        except (OSError, subprocess.CalledProcessError, IndexError):
            pass
    sys.exit('no tailnet address (is Tailscale up?)')


class Files(http.server.BaseHTTPRequestHandler):
    """GET a file of --serve; PUT one of the --fetch names into --out"""
    def log_message(self, *args):
        pass

    def do_GET(self):
        f = (a.serve / self.path.lstrip('/')) if a.serve else None
        if not f or '..' in self.path or not f.is_file():
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header('Content-Length', str(f.stat().st_size))
        self.end_headers()
        with f.open('rb') as src:
            shutil.copyfileobj(src, self.wfile)

    def do_PUT(self):
        name = self.path.removeprefix('/up/')
        if name not in a.fetch:
            self.send_error(403)
            return
        n = int(self.headers.get('Content-Length', 0))
        with (a.out / name).open('wb') as dst:
            while n:
                chunk = self.rfile.read(min(n, 1 << 20))
                if not chunk:
                    break
                dst.write(chunk)
                n -= len(chunk)
        print(f'received {name}', file=sys.stderr, flush=True)
        self.send_response(204)
        self.end_headers()


def api(method, path, body=None):
    req = urllib.request.Request(a.cue.rstrip('/') + path, method=method,
                                 data=json.dumps(body).encode() if body is not None else None,
                                 headers={'Content-Type': 'application/json'})
    with urllib.request.urlopen(req, timeout=60) as r:
        return r.read()


ip = tailnet_ip()
srv = http.server.ThreadingHTTPServer((ip, 0), Files)
threading.Thread(target=srv.serve_forever, daemon=True).start()
url = f'http://{ip}:{srv.server_port}'
script = f'SERVE_URL={url}\n' + a.script.read_text()
b64 = base64.b64encode(gzip.compress(script.encode(), 9)).decode()
ups = ''.join(f' [ -f "$J/{n}" ] && curl -fsS -T "$J/{n}" {url}/up/{n};' for n in a.fetch)
command = (f'J=/tmp/{job_id}; mkdir -p "$J" && cd "$J" && echo {b64} | base64 -d | gunzip > job.sh && '
           f'export HOME="$J/home" && mkdir -p "$HOME"; bash ./job.sh; rc=$?;{ups} exit $rc')
job = {'id': job_id, 'submitter': a.submitter, 'image': a.image, 'command': command, 'env': {},
       'placement': {'node_attributes': {'os': 'linux', 'arch': 'amd64'}},
       'cpus': a.cpus, 'mem': a.mem, 'gpus': 0, 'max_runtime_seconds': a.timeout, 'result_max_bytes': 4096}
d = {}
try:
    api('POST', '/jobs', job)
    print(f'queued {job_id} (a linux/amd64 machine is started for it if none is up)', file=sys.stderr, flush=True)
    last, t0 = None, time.monotonic()
    while True:
        if time.monotonic() - t0 > a.timeout + a.wait:
            raise TimeoutError('the job neither ran nor ended in time')
        try:
            d = json.loads(api('GET', f'/jobs/{job_id}'))
        except urllib.error.HTTPError as e:
            if e.code == 404:
                raise RuntimeError(f'cue no longer has {job_id} (the queue was reset?): submit again') from None
            raise
        inst = (d.get('instances') or [{}])[-1]
        now = (d['status'], inst.get('state'), inst.get('reason_code'))
        if now != last:
            print(f'{int(time.monotonic() - t0)}s {d["status"]} {inst.get("state") or ""} {inst.get("reason_code") or ""}', file=sys.stderr, flush=True)
            last = now
        if d['status'] in ('succeeded', 'failed', 'cancelled') and inst.get('result') is not None:
            break
        if inst.get('state') in ('TASK_LOST', 'TASK_GONE', 'TASK_DROPPED') and not d.get('retries_remaining'):
            raise RuntimeError(f'the machine was lost ({inst.get("node_host")}): {inst["state"]}')
        time.sleep(10)
except BaseException:
    try:                                          # (interrupted or timed out: the job goes too)
        api('DELETE', f'/jobs/{job_id}?submitter={a.submitter}')
    except Exception:
        pass
    raise
finally:
    srv.shutdown()
    (a.out / 'job.json').write_text(json.dumps(d, indent=2) + '\n')
k = len(d.get('instances') or [1]) - 1
try:
    log = api('GET', f'/jobs/{job_id}/instances/{k}/logs?file=stdout')
    try:                                          # (cue wraps the log: {"file", "offset", "size", "data"})
        log = json.loads(log)['data'].encode()
    except (ValueError, KeyError, TypeError):
        pass
    (a.out / 'stdout').write_bytes(log)
except Exception as e:                            # (the node may have deleted it: the result's tail is kept by cue)
    (a.out / 'stdout').write_text((d.get('instances') or [{}])[-1].get('result') or '')
    print(f'stdout: the log is gone ({e}); kept the result tail', file=sys.stderr)
sys.exit(0 if d['status'] == 'succeeded' else 1)
