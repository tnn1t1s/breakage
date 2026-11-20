#!/usr/bin/env python3
"""Run one native shell task on hetzner-ax41 (linux/amd64) through the medios
scheduler API, holding benchmark_slot:1 for its whole run, then fetch files from
its sandbox. Stdlib only. Adapted from medios-cloud examples/hft-portable/run-smoke.py.

  hetz_run.py SCRIPT.sh [--fetch NAME ...] [--out DIR] [--cpus 4] [--mem 8192] [--timeout 3600]

SCRIPT.sh runs with the sandbox as its working directory. Files named with
--fetch (relative to the sandbox) are copied to --out after the task ends.
Text only: base64 binaries inside the script.
"""
import argparse, base64, copy, gzip, json, pathlib, sys, time, urllib.parse, urllib.request, uuid

p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument('script', type=pathlib.Path)
p.add_argument('--fetch', nargs='*', default=[])
p.add_argument('--out', type=pathlib.Path, default=pathlib.Path('hetz-out'))
p.add_argument('--cpus', type=float, default=4.)
p.add_argument('--mem', type=float, default=8192.)
p.add_argument('--timeout', type=int, default=3600)
p.add_argument('--controller', default='http://100.125.226.53:5150')
p.add_argument('--host', default='hetzner-ax41')
p.add_argument('--role', default='hft-benchmark')
p.add_argument('--principal', default='operator:tnn1t1s')
a = p.parse_args()
a.out.mkdir(parents=True, exist_ok=True)
run = 'fm1-build-' + uuid.uuid4().hex[:10]
script = a.script.read_text()
fid = stream = response = node = None
statuses = []
TERMINAL = {'TASK_FINISHED', 'TASK_FAILED', 'TASK_ERROR', 'TASK_KILLED', 'TASK_LOST',
            'TASK_DROPPED', 'TASK_GONE', 'TASK_GONE_BY_OPERATOR'}

def call(body):
    headers = {'Content-Type': 'application/json', 'Accept': 'application/json'}
    if fid:
        body['framework_id'] = {'value': fid}
        headers['Medios-Stream-Id'] = stream
    req = urllib.request.Request(a.controller.rstrip('/') + '/api/v1/scheduler',
                                 data=json.dumps(body).encode(), headers=headers)
    return urllib.request.urlopen(req, timeout=40)

def send(body):
    with call(body):
        pass

def read_file(path):
    out, off = [], 0
    while True:
        q = urllib.parse.urlencode({'path': path, 'offset': off, 'length': 1 << 20})
        url = f"http://{node['hostname']}:{node['port']}/files/read?{q}"
        data = json.load(urllib.request.urlopen(url, timeout=60))['data']
        if not data:
            return ''.join(out)
        out.append(data)
        off += len(data.encode())

state_final = None
try:
    print('reading cluster state…', file=sys.stderr, flush=True)
    state = json.load(urllib.request.urlopen(a.controller.rstrip('/') + '/state', timeout=120))
    node = next(n for n in state['nodes'] if n['active'] and n['attributes'].get('host') == a.host)
    pool = node['resources'] if a.role == '*' else node['reserved_resources'].get(a.role, {})   # ('*': the unreserved pool)
    assert pool.get('benchmark_slot', 0) >= 1, f"no benchmark_slot for role {a.role} (reserved: {list(node['reserved_resources'])}; try --role '*')"
    response = call({'type': 'SUBSCRIBE', 'subscribe': {'framework_info': {
        'name': run, 'user': 'tnn1t1s', 'principal': a.principal,
        'role': a.role, 'failover_timeout': 60}}})
    stream = response.headers['Medios-Stream-Id']
    launched = False
    deadline = time.monotonic() + a.timeout + 300
    while time.monotonic() < deadline:
        length = response.readline()
        if not length:
            raise RuntimeError('subscription disconnected')
        if not length.strip():
            continue
        size = int(length)
        data = bytearray()
        while len(data) < size:
            block = response.read(size - len(data))
            if not block:
                raise RuntimeError('truncated RecordIO record')
            data.extend(block)
        event = json.loads(data)
        t = event['type']
        if t == 'SUBSCRIBED':
            fid = event['subscribed']['framework_id']['value']
        elif t == 'OFFERS':
            for offer in event['offers']['offers']:
                need = {'cpus': a.cpus, 'mem': a.mem, 'benchmark_slot': 1.}
                resources = []
                if not launched and offer['node_id']['value'] == node['id']:
                    for r in offer['resources']:
                        rem = need.get(r['name'], 0)
                        if rem > 0 and r['type'] == 'SCALAR':
                            item = copy.deepcopy(r)
                            amt = min(rem, item['scalar']['value'])
                            item['scalar']['value'] = amt
                            need[item['name']] -= amt
                            resources.append(item)
                if launched or any(v > 1e-8 for v in need.values()):
                    send({'type': 'DECLINE', 'decline': {'offer_ids': [offer['id']],
                          'filters': {'refuse_seconds': 5}}})
                    continue
                # ship the script inside the command itself (no artifact server needed)
                # (gzipped first: Linux caps one argument at 128 KiB, and the job carries the patch)
                b64 = base64.b64encode(gzip.compress(script.encode(), 9)).decode()
                task = {'name': run, 'task_id': {'value': run}, 'node_id': offer['node_id'],
                        'principal': a.principal, 'resources': resources,
                        'command': {'shell': True, 'user': 'tnn1t1s', 'value': (
                            f"echo {b64} | base64 -d | gunzip > job.sh && export HOME=$PWD/home && "
                            f"mkdir -p $HOME && exec timeout {a.timeout} bash ./job.sh")}}
                (a.out / 'task.json').write_text(json.dumps(task, indent=2) + '\n')
                send({'type': 'ACCEPT', 'accept': {'offer_ids': [offer['id']],
                      'operations': [{'type': 'LAUNCH', 'launch': {'task_infos': [task]}}]}})
                launched = True
                print(f'launched {run} on {a.host}', file=sys.stderr, flush=True)
        elif t == 'UPDATE':
            status = event['update']['status']
            statuses.append(status)
            if status.get('uuid'):
                send({'type': 'ACKNOWLEDGE', 'acknowledge':
                      {k: status[k] for k in ('node_id', 'task_id', 'uuid')}})
            print(status['state'], status.get('message', ''), file=sys.stderr, flush=True)
            if status['state'] in TERMINAL:
                state_final = status['state']
                break
        elif t == 'ERROR':
            raise RuntimeError(event)
    else:
        raise TimeoutError('deadline passed')
    (a.out / 'statuses.json').write_text(json.dumps(statuses, indent=2) + '\n')
    container = next((s['container_status']['container_id']['value'] for s in statuses
                      if s.get('container_status', {}).get('container_id')), None)
    executor = next((s['executor_id']['value'] for s in statuses if s.get('executor_id')), None)
    if container and executor:
        sandbox = (f"/srv/medios/node/nodes/{node['id']}/frameworks/{fid}/"
                   f"executors/{executor}/runs/{container}")
        for name in ['stdout', 'stderr'] + a.fetch:
            try:
                (a.out / pathlib.Path(name).name).write_text(read_file(sandbox + '/' + name))
            except Exception as e:
                print(f'fetch {name}: {e}', file=sys.stderr)
    print(f'{run}: {state_final}', file=sys.stderr)
finally:
    if fid:
        try:
            send({'type': 'TEARDOWN'})
        except Exception as e:
            print('teardown:', e, file=sys.stderr)
    if response:
        response.close()
sys.exit(0 if state_final == 'TASK_FINISHED' else 1)
