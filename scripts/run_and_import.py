import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    p = argparse.ArgumentParser(description="Run Brownian Motor and import its journal")
    p.add_argument("--cli", required=True, type=Path)
    p.add_argument("--db", required=True, type=Path)
    p.add_argument("--output-dir", required=True, type=Path)
    p.add_argument("--importer", type=Path, default=Path(__file__).with_name("import_runs.py"))
    p.add_argument("--trajectory", action="store_true", help="Save CSV inside the attempt directory")
    p.add_argument("args", nargs=argparse.REMAINDER)
    a = p.parse_args()
    args = a.args[1:] if a.args[:1] == ["--"] else a.args
    if any(x.split("=", 1)[0].lstrip("-") in {"jsonl", "trajectory-dir", "help", "h", "help-all"} for x in args):
        p.error("The wrapper owns --jsonl and --trajectory-dir; use --trajectory. Run the CLI directly for help.")
    if not all(x.is_file() for x in (a.cli, a.db, a.importer)):
        p.error("CLI, database and importer must already exist")
    try:
        a.output_dir.mkdir(parents=True, exist_ok=True)
        folder = Path(tempfile.mkdtemp(prefix="attempt-", dir=a.output_dir.resolve()))
        log = folder / "run.jsonl"
        cmd = [str(a.cli.resolve()), *args, "--jsonl", str(log)]
        if a.trajectory:
            cmd += ["--trajectory-dir", str(folder / "trajectories")]
        record = dict(command=cmd, cwd=str(Path.cwd()), cli_exit=None, import_exit=None, journal_present=False, error=None)
        def save():
            tmp = folder / "attempt.tmp"
            tmp.write_text(json.dumps(record, ensure_ascii=False, indent=2), encoding="utf-8")
            tmp.replace(folder / "attempt.json")
        save()
        print(f"Attempt: {folder}", flush=True)
        try:
            record["cli_exit"] = subprocess.run(cmd).returncode
            record["journal_present"] = log.is_file() and log.stat().st_size > 0
            save()
            if record["journal_present"]:
                record["import_exit"] = subprocess.run([sys.executable, str(a.importer.resolve()), "--db", str(a.db.resolve()), str(log)]).returncode
        except (OSError, KeyboardInterrupt) as exc:
            record["error"] = str(exc) or type(exc).__name__
        finally:
            save()
        print(f"CLI exit: {record['cli_exit']}; import exit: {record['import_exit']}", flush=True)
        if record["error"] or record["cli_exit"] is None: return 3
        if record["journal_present"] and record["import_exit"] != 0: return 3
        if record["cli_exit"] != 0: return record["cli_exit"] if 0 < record["cli_exit"] < 256 else 3
        return 0 if record["import_exit"] == 0 else 3
    except OSError as exc:
        print(exc, file=sys.stderr); return 3

if __name__ == "__main__": sys.exit(main())
