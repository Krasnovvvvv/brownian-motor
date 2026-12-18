PRAGMA foreign_keys = ON;
BEGIN;
CREATE TABLE potential_definitions (
 sha256 TEXT PRIMARY KEY NOT NULL CHECK(length(sha256)=64),
 content BLOB NOT NULL, declared_id TEXT, format_version INTEGER
) STRICT;
CREATE TABLE runs (
 run_id TEXT PRIMARY KEY NOT NULL, source TEXT NOT NULL CHECK(source IN ('cli','gui')),
 started_at_utc TEXT, finished_at_utc TEXT,
 status TEXT NOT NULL CHECK(status IN ('incomplete','completed','failed','cancelled')),
 config_json TEXT NOT NULL CHECK(json_valid(config_json) AND json_type(config_json)='object'),
 potential_id TEXT, potential_sha256 TEXT REFERENCES potential_definitions(sha256),
 potential_parameters_json TEXT CHECK(json_valid(potential_parameters_json) AND json_type(potential_parameters_json)='object'),
 dt REAL CHECK(dt>0), seed INTEGER, dynamics_model TEXT, modulation_kind TEXT,
 compute_backend TEXT, cuda_precision TEXT, force_backend TEXT, build_id TEXT
) STRICT;
CREATE TABLE run_results (
 run_id TEXT PRIMARY KEY NOT NULL REFERENCES runs(run_id), measurement_time REAL,
 raw_velocity REAL, raw_se REAL, raw_ci95_lower REAL, raw_ci95_upper REAL,
 cv_velocity REAL, cv_se REAL, cv_ci95_lower REAL, cv_ci95_upper REAL, cv_method TEXT,
 mean_x_final REAL, elapsed_seconds REAL, throughput_million_updates_per_second REAL,
 statistics_json TEXT CHECK(json_valid(statistics_json) AND json_type(statistics_json)='object')
) STRICT;
CREATE TABLE run_events (
 run_id TEXT NOT NULL REFERENCES runs(run_id), fingerprint TEXT NOT NULL,
 event_type TEXT NOT NULL, timestamp_utc TEXT, schema_version INTEGER,
 payload_json TEXT NOT NULL CHECK(json_valid(payload_json) AND json_type(payload_json)='object'),
 PRIMARY KEY(run_id, fingerprint)
) STRICT;
CREATE TABLE run_artifacts (
 artifact_id INTEGER PRIMARY KEY, run_id TEXT NOT NULL REFERENCES runs(run_id),
 artifact_key TEXT NOT NULL, kind TEXT NOT NULL, format_version INTEGER,
 export_status TEXT NOT NULL CHECK(export_status IN ('pending','saved','failed')),
 import_status TEXT NOT NULL CHECK(import_status IN ('pending','imported','missing','invalid','not_applicable')),
 relative_path TEXT, sha256 TEXT, point_count INTEGER CHECK(point_count>=0), error TEXT,
 UNIQUE(run_id, artifact_key)
) STRICT;
CREATE TABLE trajectory_points (
 artifact_id INTEGER NOT NULL REFERENCES run_artifacts(artifact_id),
 step INTEGER NOT NULL CHECK(step>=0), time REAL NOT NULL CHECK(time>=0), mean_x REAL NOT NULL,
 PRIMARY KEY(artifact_id,step)
) STRICT, WITHOUT ROWID;
CREATE INDEX runs_analysis ON runs(potential_id,dynamics_model,modulation_kind,dt,seed);
PRAGMA user_version=1;
COMMIT;
