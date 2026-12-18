import argparse, csv, hashlib, io, json, math, sqlite3, sys
from pathlib import Path
from collections import defaultdict

def encode(x):
    return json.dumps(x, sort_keys=True, ensure_ascii=False, allow_nan=False, separators=(',', ':'))

def put(c, table, keys, row):
    cols = ','.join(row)
    updates = ','.join(f'{k}=excluded.{k}' for k in row if k not in keys)
    tail = 'DO UPDATE SET '+updates if updates else 'DO NOTHING'
    c.execute(f"INSERT INTO {table} ({cols}) VALUES ({','.join('?' for _ in row)}) ON CONFLICT ({','.join(keys)}) {tail}", tuple(row.values()))

def one(events, name):
    items = {encode(e): e for e in events if e['event'] == name}
    if len(items)>1: raise ValueError(f'conflicting {name} events')
    return next(iter(items.values()), {})

def read_points(path, meta):
    raw=path.read_bytes()
    reader=csv.DictReader(io.StringIO(raw.decode('utf-8-sig'), newline=''))
    if reader.fieldnames != ['step','time','mean_x']: raise ValueError('invalid CSV header')
    points=[]
    for r in reader:
        if None in r: raise ValueError('extra CSV fields')
        s,t,x=int(r['step']),float(r['time']),float(r['mean_x'])
        if s<0 or t<0 or not all(map(math.isfinite,(t,x))) or (points and (s<=points[-1][0] or t<=points[-1][1])): raise ValueError('invalid point order or value')
        points.append((s,t,x))
    if not points or (len(points),points[0][0],points[-1][0]) != (meta['points'],meta['first_step'],meta['last_step']): raise ValueError('CSV does not match trajectory metadata')
    return hashlib.sha256(raw).hexdigest(),points

def process(c, rid, incoming):
    old=c.execute('SELECT payload_json FROM run_events WHERE run_id=?',(rid,)).fetchall()
    events=[json.loads(r[0]) for r in old]+[e for e,_ in incoming]
    start=one(events,'simulation_started'); done=one(events,'simulation_completed'); failure=one(events,'simulation_failed'); cancelled=one(events,'simulation_cancelled'); stats=one(events,'simulation_statistics'); force=one(events,'potential_backend_prepared'); saved=one(events,'trajectory_saved'); bad=one(events,'trajectory_failed')
    if not start or sum(bool(x) for x in (done,failure,cancelled))>1 or (saved and bad): raise ValueError('missing start or conflicting terminal events')
    terminal=done or failure or cancelled
    status='cancelled' if cancelled or stats.get('cancelled') else 'completed' if done else 'failed' if failure else 'incomplete'
    params=start.get('potential_parameters')
    put(c,'runs',['run_id'],dict(run_id=rid,source='cli',started_at_utc=start.get('timestamp'),finished_at_utc=terminal.get('timestamp'),status=status,config_json=encode(start),potential_id=start.get('potential_id'),potential_parameters_json=encode(params) if params is not None else None,dt=start.get('dt'),seed=start.get('seed'),dynamics_model=start.get('dynamics',{}).get('model'),modulation_kind=start.get('modulation',{}).get('kind'),compute_backend=done.get('compute_backend') or stats.get('compute_backend'),cuda_precision=done.get('cuda_precision') or stats.get('cuda_precision'),force_backend=force.get('force_backend'),build_id=start.get('build_id')))
    digest=start.get('potential_sha256')
    ref=start.get('potential_snapshot')
    snapshot_issue=None
    if digest is not None or ref is not None:
        if not isinstance(digest,str) or len(digest)!=64 or any(ch not in '0123456789abcdef' for ch in digest):
            raise ValueError('invalid potential SHA-256')
        if ref != f'potentials/{digest}.bmpotential': raise ValueError('invalid potential snapshot path')
        present=c.execute('SELECT content FROM potential_definitions WHERE sha256=?',(digest,)).fetchone()
        for e, source in incoming:
            if e!=start: continue
            try:
                with (source.parent/ref).open('rb') as f: content=f.read(1048577)
                if len(content)>1048576 or hashlib.sha256(content).hexdigest()!=digest:
                    raise ValueError('potential snapshot hash mismatch or size limit exceeded')
                c.execute('INSERT INTO potential_definitions(sha256,content,declared_id) VALUES(?,?,?) ON CONFLICT(sha256) DO NOTHING',(digest,content,start.get('potential_id')))
                present=(content,)
            except FileNotFoundError:
                if not present: snapshot_issue='potential snapshot missing: '+ref
            except (OSError,ValueError) as exc: snapshot_issue=str(exc)
        if present:
            if hashlib.sha256(present[0]).hexdigest()!=digest: raise ValueError('stored potential snapshot hash mismatch')
            c.execute('UPDATE runs SET potential_sha256=? WHERE run_id=?',(digest,rid))
    for e, _ in incoming:
        payload=encode(e)
        c.execute('INSERT OR IGNORE INTO run_events(run_id,fingerprint,event_type,timestamp_utc,schema_version,payload_json) VALUES(?,?,?,?,?,?)',(rid,hashlib.sha256(payload.encode()).hexdigest(),e['event'],e.get('timestamp'),e['schema_version'],payload))
    if stats or done:
        fields=dict(raw_velocity='mean_velocity',raw_se='velocity_standard_error',raw_ci95_lower='velocity_ci95_lower',raw_ci95_upper='velocity_ci95_upper',cv_velocity='control_variate_velocity',cv_se='control_variate_standard_error',cv_ci95_lower='control_variate_ci95_lower',cv_ci95_upper='control_variate_ci95_upper',cv_method='control_variate_method',measurement_time='measurement_time')
        result={k:stats.get(v) for k,v in fields.items()}
        if result['raw_velocity'] is None: result['raw_velocity']=done.get('mean_velocity')
        put(c,'run_results',['run_id'],dict(run_id=rid,**result,**{k:done.get(k) for k in ('mean_x_final','elapsed_seconds','throughput_million_updates_per_second')},statistics_json=encode(stats) if stats else None))
    if not (saved or bad or start.get('trajectory_requested')): return snapshot_issue
    row=dict(run_id=rid,artifact_key='trajectory',kind='trajectory',export_status='saved' if saved else 'failed' if bad else 'pending',import_status='not_applicable' if bad else 'pending',relative_path=saved.get('path'),format_version=saved.get('trajectory_schema_version'),point_count=saved.get('points'),error=bad.get('error'))
    previous=c.execute("SELECT sha256,import_status FROM run_artifacts WHERE run_id=? AND artifact_key='trajectory'",(rid,)).fetchone()
    points=[]
    if saved:
        candidates=[source.parent/saved['path'] for e,source in incoming if e==saved]
        if not candidates and previous and previous[1]=='imported': return snapshot_issue
        row['import_status']='missing'
        errors=[]
        for path in candidates:
            try:
                if saved.get('trajectory_schema_version')!=1: raise ValueError('unsupported trajectory schema')
                sha, pts=read_points(path,saved)
                if previous and previous[0] and previous[0]!=sha: raise ValueError('CSV checksum conflicts with imported copy')
                if points and row['sha256']!=sha: raise ValueError('different CSV copies for the same run')
                points=pts; row.update(sha256=sha,import_status='imported',error=None)
            except (OSError,ValueError,TypeError,KeyError,csv.Error) as exc:
                errors.append(str(exc))
                if not isinstance(exc,FileNotFoundError) and not points: row['import_status']='invalid'
        if errors and not points:
            if previous and previous[1]=='imported': return '; '.join(filter(None,[snapshot_issue,*errors]))
            row['error']='; '.join(errors)
        if points and errors: row['error']='; '.join(errors)
    put(c,'run_artifacts',['run_id','artifact_key'],row)
    if points:
        aid=c.execute("SELECT artifact_id FROM run_artifacts WHERE run_id=? AND artifact_key='trajectory'",(rid,)).fetchone()[0]
        c.executemany('INSERT OR IGNORE INTO trajectory_points VALUES (?,?,?,?)',((aid,*pt) for pt in points))
    trajectory_issue=(row['error'] or 'trajectory file not supplied') if saved and (row['import_status']!='imported' or row['error']) else None
    return '; '.join(filter(None,[snapshot_issue,trajectory_issue])) or None

def main():
    p=argparse.ArgumentParser(description='Import Brownian Motor CLI v1 JSONL and referenced CSV files')
    p.add_argument('--db',required=True,type=Path); p.add_argument('logs',nargs='+',type=Path); a=p.parse_args()
    groups=defaultdict(list)
    try:
        for path in a.logs:
            with path.open(encoding='utf-8-sig') as file:
                for n,line in enumerate(file,1):
                    if not line.strip(): continue
                    try:
                        e=json.loads(line); encode(e)
                        if type(e['schema_version']) is not int or e['schema_version']!=1 or not isinstance(e['run_id'],str) or not e['run_id'] or not isinstance(e['event'],str): raise ValueError('expected CLI event v1')
                        groups[e['run_id']].append((e,path.resolve()))
                    except (ValueError,TypeError,KeyError) as exc: raise ValueError(f'{path}:{n}: {exc}') from exc
        if not a.db.is_file(): raise ValueError('database not found; apply schema_v1.sql first')
        with sqlite3.connect(a.db) as c:
            c.execute('PRAGMA foreign_keys=ON')
            if c.execute('PRAGMA user_version').fetchone()[0]!=1: raise ValueError('expected database schema v1')
            issues=0; accepted=0
            for rid, incoming in groups.items():
                try:
                    with c:
                        c.execute('BEGIN IMMEDIATE')
                        warning=process(c,rid,incoming)
                    accepted+=1
                    if warning: print(f'{rid}: {warning}',file=sys.stderr); issues+=1
                except (ValueError,TypeError,KeyError,AttributeError,OverflowError,sqlite3.Error) as exc:
                    print(f'{rid}: {exc}',file=sys.stderr); issues+=1
            print(f'Runs accepted: {accepted}; issues: {issues}')
            return int(bool(issues))
    except (OSError,ValueError,sqlite3.Error) as exc:
        print(exc,file=sys.stderr); return 2

if __name__=='__main__': sys.exit(main())
