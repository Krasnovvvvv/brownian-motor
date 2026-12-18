import argparse, itertools, json, subprocess, sys, tempfile
from decimal import Decimal, InvalidOperation
from pathlib import Path

def plan(cfg):
    fixed=cfg['fixed']; sweep=cfg['sweep']; burn=Decimal(str(cfg['burn_in_time']))
    if not burn.is_finite() or burn<0: raise ValueError('invalid burn_in_time')
    if not sweep or not all(isinstance(v,list) and v for v in sweep.values()): raise ValueError('sweep requires nonempty arrays')
    forbidden={'jsonl','trajectory-dir','burn-in-steps'}
    parameter_sweep={k[6:]:v for k,v in sweep.items() if k.startswith('param.') }
    if '' in parameter_sweep or (parameter_sweep and 'param' in sweep): raise ValueError('use either param objects or param.NAME axes')
    for key in fixed.keys() | (sweep.keys() - {'param.'+k for k in parameter_sweep}):
        if key in forbidden or not key or not all(c.isascii() and (c.isalnum() or c=='-') for c in key): raise ValueError('invalid or reserved option: '+key)
    for values in itertools.product(*sweep.values()):
        axes=dict(zip(sweep,values))
        opts={**fixed,**{k:v for k,v in axes.items() if not k.startswith('param.')}}
        if parameter_sweep:
            base=opts.get('param',{})
            if not isinstance(base,dict): raise ValueError('fixed.param must be an object')
            opts['param']={**base,**{k:axes['param.'+k] for k in parameter_sweep}}
        dt=Decimal(str(opts['dt'])); total=Decimal(str(opts['total-time']))
        if not dt.is_finite() or not total.is_finite() or not 0<dt or total<=burn: raise ValueError('invalid time grid')
        n=burn/dt
        if n!=n.to_integral_value(): raise ValueError(f'burn_in_time not divisible by dt={dt}')
        opts['burn-in-steps']=int(n)
        args=[]
        for k,v in opts.items():
            if k=='param':
                if not isinstance(v,dict): raise ValueError('param must be an object')
                args.extend(f'--param={name}={scalar(x)}' for name,x in v.items())
            else: args.append(f'--{k}={scalar(v)}')
        yield args

def scalar(v):
    if type(v) not in (str,int,float): raise ValueError('expected scalar option')
    return str(v)

def main():
    p=argparse.ArgumentParser(); p.add_argument('config',type=Path)
    for k in ('cli','db','output-dir'): p.add_argument('--'+k,type=Path,required=True)
    p.add_argument('--dry-run',action='store_true'); a=p.parse_args()
    try:
        cfg=json.loads(a.config.read_text(encoding='utf-8-sig'),parse_float=str)
        if type(cfg.get('trajectory',False)) is not bool: raise ValueError('trajectory must be boolean')
        jobs=list(plan(cfg)); wrapper=Path(__file__).with_name('run_and_import.py')
        for i,args in enumerate(jobs,1): print(i,json.dumps(args,ensure_ascii=False),flush=True)
        if a.dry_run:return 0
        if not all(x.is_file() for x in (a.cli,a.db,wrapper)): raise ValueError('missing CLI, database or wrapper')
        a.output_dir.mkdir(parents=True,exist_ok=True)
        root=Path(tempfile.mkdtemp(prefix='series-',dir=a.output_dir.resolve())); print(f'Series: {root}',flush=True)
        (root/'config.json').write_bytes(a.config.read_bytes())
        for i,args in enumerate(jobs,1):
            dest=root/f'job-{i:04d}'; cmd=[sys.executable,str(wrapper),'--cli',str(a.cli),'--db',str(a.db),'--output-dir',str(dest)]
            if cfg.get('trajectory'):cmd.append('--trajectory')
            code=subprocess.run([*cmd,'--',*args]).returncode
            ids=[]
            for log in dest.glob('attempt-*/run.jsonl'):
                for line in log.read_text(encoding='utf-8-sig').splitlines():
                    try:e=json.loads(line)
                    except ValueError:continue
                    if e.get('event')=='simulation_started':ids.append(e.get('run_id'))
            with (root/'series.jsonl').open('a',encoding='utf-8') as f:f.write(json.dumps(dict(job=i,args=args,exit_code=code,run_ids=ids))+'\n')
            if code or len(ids)!=1: print(f'Stopped at job {i}; see {dest}',file=sys.stderr);return 1
        return 0
    except (OSError,ValueError,TypeError,KeyError,AttributeError,InvalidOperation) as e: print(e,file=sys.stderr);return 2

if __name__=='__main__':sys.exit(main())
