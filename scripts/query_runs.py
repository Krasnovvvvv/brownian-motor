import argparse, csv, math, sqlite3, sys
from pathlib import Path

FIELDS = dict(status='r.status', potential_id='r.potential_id', sha256='r.potential_sha256', dynamics='r.dynamics_model', precision='r.cuda_precision', backend='r.compute_backend', modulation='r.modulation_kind', seed='r.seed', dt='r.dt')
SQL = """SELECT r.run_id,r.status,r.potential_id,r.potential_sha256,r.potential_parameters_json,
 r.dynamics_model,r.modulation_kind,r.compute_backend,r.cuda_precision,r.force_backend,r.dt,r.seed,
 s.measurement_time,s.raw_velocity,s.raw_se,s.cv_velocity,s.cv_se,s.cv_ci95_lower,s.cv_ci95_upper
 FROM runs r LEFT JOIN run_results s ON s.run_id=r.run_id"""

def param(text):
    key,sep,value=text.partition('=')
    try:
        n=float(value)
        if not key or not sep or not math.isfinite(n): raise ValueError()
    except ValueError: raise argparse.ArgumentTypeError('expected NAME=finite_number')
    return key,n

def main():
    p=argparse.ArgumentParser(description='Query Brownian Motor runs; one CSV row per run')
    p.add_argument('--db',type=Path,required=True)
    for key in FIELDS:
        p.add_argument('--'+key.replace('_','-'),type={'dt':float,'seed':int}.get(key,str))
    p.add_argument('--param',type=param,action='append',default=[])
    p.add_argument('--csv',type=Path,help='write a new CSV; default is stdout')
    a=p.parse_args(); conditions=[]; values=[]
    for key,col in FIELDS.items():
        value=getattr(a,key)
        if value is not None: conditions.append(col+' = ?'); values.append(value)
    for key,value in a.param:
        conditions.append("EXISTS (SELECT 1 FROM json_each(r.potential_parameters_json) j WHERE j.key=? COLLATE BINARY AND j.type IN ('real','integer') AND j.atom=?)")
        values.extend((key,value))
    sql=SQL+(' WHERE '+' AND '.join(conditions) if conditions else '')+' ORDER BY r.started_at_utc,r.run_id'
    def write(file, rows):
        writer=csv.writer(file,lineterminator='\n'); writer.writerow([d[0] for d in rows.description]); writer.writerows(rows)
    try:
        with sqlite3.connect(a.db.resolve().as_uri()+'?mode=ro',uri=True) as db:
            if db.execute('PRAGMA user_version').fetchone()[0]!=1: raise ValueError('expected schema v1')
            rows=db.execute(sql,values)
            if a.csv:
                with a.csv.open('x',encoding='utf-8-sig',newline='') as file: write(file,rows)
            else: write(sys.stdout,rows)
    except (OSError,ValueError,sqlite3.Error) as exc:
        print(exc,file=sys.stderr); return 1
    return 0

if __name__=='__main__': sys.exit(main())
