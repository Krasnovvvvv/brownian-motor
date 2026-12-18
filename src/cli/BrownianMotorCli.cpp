#include "gui/SimulationWorker.h"
#include "core/DynamicsJson.h"
#include "core/InitialPositionJson.h"
#include "core/PotentialConfigParser.h"
#include "core/ExpressionEvaluator.h"
#include "core/PotentialDerivativeCheck.h"
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QFile>
#include <QDir>
#include <QSaveFile>
#include <vector>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QTextStream>
#include <QUuid>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("brownian-motor-cli");
    QTextStream out(stdout), err(stderr);
    QCommandLineParser p;
    p.setApplicationDescription("Brownian motor: headless fast simulations");
    p.addHelpOption();
    auto option = [&](const char *name, const char *description, const char *fallback = "") {
        p.addOption(QCommandLineOption(QString::fromLatin1(name), QString::fromLatin1(description),
                                       QStringLiteral("value"), QString::fromLatin1(fallback)));
    };
    option("jsonl", "Append versioned experiment events to this file (parent must exist).",
           "brownian-motor-runs.jsonl");
    option("device", "cpu or gpu", "cpu");
    option("precision", "GPU only: float (mixed) or double", "float");
    option("potential", "Path to .bmpotential or .json; omit for built-in.");
    option("param", "Potential parameter ID=value; repeat for multiple parameters.");
    option("force", "auto, exact, or lookup", "auto");
    option("lookup-intervals", "Force table resolution", "16384");
    option("v1", "Built-in first harmonic amplitude", "0.20");
    option("v2", "Built-in second harmonic amplitude", "0.10");
    option("dynamics", "overdamped or inertial", "overdamped");
    option("inertia-ratio", "Inertial model parameter; required for inertial.");
    option("initial-velocity", "thermal or zero", "zero");
    option("particles", "Number of particles", "2000");
    option("total-time", "Simulation duration", "100");
    option("dt", "Physical time step", "0.001");
    option("burn-in-steps", "Discard this many initial steps", "0");
    option("seed", "Unsigned 32-bit seed", "42");
    option("workers", "CPU workers; 0 means auto", "0");
    option("x0", "Point initial position", "0");
    option("modulation", "constant, rectangular, markov, periodic-steps, sinusoidal, or legacy", "constant");
    option("factor", "Constant factor", "1");
    option("factor-a", "Factor A", "1");
    option("factor-b", "Factor B", "-0.3333333333333333");
    option("duration-a", "Rectangular duration A", "10");
    option("duration-b", "Rectangular duration B", "10");
    option("gamma-a", "Markov transition rate A to B", "1");
    option("gamma-b", "Markov transition rate B to A", "1");
    option("steps-a", "Periodic dwell steps A", "150");
    option("steps-b", "Periodic dwell steps B", "150");
    option("offset", "Sinusoidal offset", "0");
    option("amplitude", "Sinusoidal amplitude", "1");
    option("period", "Sinusoidal period", "1");
    option("phase", "Sinusoidal phase in radians", "0");
    option("legacy-amplitude", "Legacy modulation amplitude", "1");
    option("legacy-epsilon", "Legacy modulation correlation time", "0.1");
    option("legacy-alpha", "Legacy modulation alpha", "-0.3333333333333333");
    option("trajectory-dir", "Save ensemble mean position CSV in this directory.");
    p.process(app);
    auto get = [&](const char *key) { return p.value(QString::fromLatin1(key)); };
    auto has = [&](const char *key) { return p.isSet(QString::fromLatin1(key)); };
    auto fail = [](const QString &message) { throw std::runtime_error(message.toStdString()); };
    auto number = [&](const QString &text) {
        bool ok = false;
        const double x = text.toDouble(&ok);
        if (!ok || !std::isfinite(x)) fail("Invalid finite number: " + text);
        return x;
    };
    auto real = [&](const char *key) { return number(get(key)); };
    auto integer = [&](const char *key, qulonglong max, qulonglong min = 0) {
        bool ok = false;
        const auto text = get(key);
        const auto n = text.toULongLong(&ok);
        if (!ok || text.startsWith('-') || n < min || n > max) fail("Out of range: --" + QString::fromLatin1(key));
        return n;
    };
    QFile log(get("jsonl"));
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool started = false, log_ok = true;
    auto event = [&](QString name, QJsonObject data) {
        data.insert("schema_version", 1);
        data.insert("run_id", id);
        data.insert("event", name);
        data.insert("timestamp", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        const auto line = QJsonDocument(data).toJson(QJsonDocument::Compact) + '\n';
        if (log.write(line) != line.size() || !log.flush()) log_ok = false;
    };
    try {
        if (!p.positionalArguments().isEmpty()) fail("Unexpected positional arguments. Use --help.");
        SimulationRequest r;
        r.interactive_mode = has("trajectory-dir");
        const auto device = get("device"), precision = get("precision"), dyn = get("dynamics");
        if (device != "cpu" && device != "gpu") fail("--device: expected cpu or gpu");
        r.use_cuda = device == "gpu";
#ifndef BM_CUDA
        if (r.use_cuda) fail("This build has no CUDA support");
#endif
        if (precision != "float" && precision != "double") fail("--precision: expected float or double");
        if (!r.use_cuda && has("precision")) fail("--precision is GPU only");
        if (r.use_cuda && has("workers")) fail("--workers is CPU only");
        [&]<class Request>(Request &request) {
            if constexpr (requires { request.cuda_double; }) request.cuda_double = precision == "double";
            else if (precision == "double") fail("This source tree lacks the runtime FP64 switch");
        }(r);
        if (dyn != "inertial" && dyn != "overdamped") fail("Invalid --dynamics");
        if (dyn == "inertial") {
            r.dynamics.model = DynamicsModel::Inertial;
            r.dynamics.inertia_ratio = real("inertia-ratio");
            const auto v = get("initial-velocity");
            if (v != "zero" && v != "thermal") fail("Invalid --initial-velocity");
            r.dynamics.initial_velocity = v == "thermal" ? InitialVelocityKind::Thermal : InitialVelocityKind::Zero;
        } else if (has("inertia-ratio") || has("initial-velocity"))
            fail("Inertial options require --dynamics inertial");
        r.n_particles = integer("particles", 10000000, 2);
        r.seed = static_cast<std::uint32_t>(integer("seed", 4294967295ULL));
        r.requested_workers = integer("workers", 1024);
        r.burn_in_steps = integer("burn-in-steps", 2000000000ULL);
        r.dt = real("dt");
        r.total_time = real("total-time");
        r.x0 = real("x0");
        const double steps = r.total_time / r.dt;
        if (r.dt <= 0 || !std::isfinite(steps) || steps < 1 || steps > 2000000000 || r.burn_in_steps >=
            std::floor(steps))
            fail("Invalid time grid or burn-in (limit: 2 billion steps)");
        r.lookup_intervals = integer("lookup-intervals", 1048576, 2);
        r.v1 = real("v1");
        r.v2 = real("v2");
        const auto mod = get("modulation");
        auto &m = r.modulation;
        QJsonObject modulation{{"kind", mod}};
        auto assign = [&](double &dst, const char *key) {
            dst = real(key);
            modulation.insert(QString::fromLatin1(key), dst);
        };
        if (mod == "constant") {
            m.kind = ModulationKind::Constant;
            assign(m.constant_factor, "factor");
        } else if (mod == "sinusoidal") {
            m.kind = ModulationKind::Sinusoidal;
            assign(m.sinusoidal_offset, "offset");
            assign(m.sinusoidal_amplitude, "amplitude");
            assign(m.sinusoidal_period, "period");
            assign(m.sinusoidal_phase, "phase");
        } else if (mod == "legacy") {
            m.kind = ModulationKind::LegacySymmetric;
            assign(r.epsilon, "legacy-epsilon");
            assign(r.alpha, "legacy-alpha");
            assign(r.modulation_amplitude, "legacy-amplitude");
        } else {
            assign(m.factor_a, "factor-a");
            assign(m.factor_b, "factor-b");
            if (mod == "rectangular") {
                m.kind = ModulationKind::RectangularPeriodic;
                assign(m.rectangular_duration_a, "duration-a");
                assign(m.rectangular_duration_b, "duration-b");
                modulation.insert("initial_state",QStringLiteral("A"));
            } else if (mod == "markov") {
                m.kind = ModulationKind::MarkovTwoState;
                assign(m.gamma_a, "gamma-a");
                assign(m.gamma_b, "gamma-b");
                modulation.insert("initial_state",QStringLiteral("stationary"));
            } else if (mod == "periodic-steps") {
                m.kind = ModulationKind::PeriodicTwoState;
                m.steps_a = integer("steps-a", 2000000000, 1);
                m.steps_b = integer("steps-b", 2000000000, 1);
                modulation.insert("steps-a", static_cast<qint64>(m.steps_a));
                modulation.insert("steps-b", static_cast<qint64>(m.steps_b));
            } else fail("Invalid --modulation");
        }
        r.modulation.validate();
        r.dynamics.validate();
        const auto force = get("force");
        if (force != "auto" && force != "exact" && force != "lookup") fail("Invalid --force");
        QJsonObject params;
        QString potentialHash, potentialSnapshot;
        QTemporaryDir potentialInput;

        if (has("potential")) {
            QFile input(get("potential"));
            if (!input.open(QIODevice::ReadOnly)) fail(input.errorString());
            const auto bytes = input.read(1048577);
            if (input.error() != QFileDevice::NoError) fail(input.errorString());
            if (bytes.size() > 1048576) fail("Potential exceeds 1 MiB");
            if (!potentialInput.isValid()) fail("Cannot create private potential snapshot directory");
            const auto name = QFileInfo(get("potential")).fileName();
            const auto parsePath = QDir(potentialInput.path()).filePath(name);
            auto save = [&](const QString &path) {
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
                    fail("Cannot save potential snapshot: " + file.errorString());
            };
            save(parsePath);
            auto parsed = PotentialConfigParser::parse_file(parsePath);
            if (!parsed.is_success()) fail(parsed.error_message);
            r.potential_definition = *parsed.definition;
            r.potential_definition->source_file_path = QFileInfo(get("potential")).absoluteFilePath().toStdString();
            potentialHash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
            const QDir base(QFileInfo(log.fileName()).absolutePath());
            if (!base.mkpath("potentials")) fail("Cannot create potential archive directory");
            potentialSnapshot = QStringLiteral("potentials/") + potentialHash + QStringLiteral(".bmpotential");
            const auto archive = base.filePath(potentialSnapshot);
            if (QFileInfo::exists(archive)) {
                QFile existing(archive);
                if (!existing.open(QIODevice::ReadOnly) || existing.read(1048577) != bytes)
                    fail("Existing potential snapshot does not match hash");
            } else save(archive);
            auto &definition = *r.potential_definition;
            if (r.use_cuda && (!definition.profile.periodic || force == "exact"))
                fail(
                    "GPU requires a periodic potential and lookup force");
            r.use_lookup_table = force == "lookup" || r.use_cuda;
            if (r.use_lookup_table && !definition.profile.periodic) fail("Lookup force requires a periodic potential");
            for (const auto &d: definition.parameters) r.potential_parameter_values[d.id] = d.default_value;
            for (const auto &entry: p.values("param")) {
                const auto eq = entry.indexOf('=');
                if (eq < 1) fail("Expected --param ID=value");
                const auto key = entry.left(eq).toStdString();
                bool found = false;
                for (const auto &d: definition.parameters)
                    if (d.id == key) {
                        const double v = number(entry.mid(eq + 1));
                        if (v < d.minimum || v > d.maximum) fail("Potential parameter out of range: " + entry);
                        r.potential_parameter_values[key] = v;
                        found = true;
                        break;
                    }
                if (!found) fail("Unknown potential parameter: " + entry);
            }
            for (const auto &[key,value]: r.potential_parameter_values)
                params.insert(
                    QString::fromStdString(key), value);
            ExpressionEvaluator evaluator{definition, r.potential_parameter_values};
            if (const auto e = check_potential_derivative(definition, evaluator)) fail(QString::fromStdString(*e));
        } else if (has("param") || force == "lookup") fail("--param and lookup require --potential");
        if (!log.open(QIODevice::WriteOnly | QIODevice::Append)) fail("Cannot open JSONL: " + log.errorString());
        QJsonObject config{
            {"mode", r.interactive_mode ? QStringLiteral("interactive") : QStringLiteral("fast")}, {"device", device},
            {"dynamics", dynamics_to_json(r.dynamics)},
            {"initial_position_distribution", initial_position_to_json(r.initial_positions, r.x0)},
            {"modulation", modulation}, {"potential_parameters", params}, {"v1", r.v1}, {"v2", r.v2},
            {"particles", static_cast<qint64>(r.n_particles)}, {"seed", static_cast<qint64>(r.seed)},
            {"dt", r.dt}, {"total_time", r.total_time}, {"burn_in_steps", static_cast<qint64>(r.burn_in_steps)},
            {"use_lookup_table", r.use_lookup_table},
            {"lookup_intervals", static_cast<qint64>(r.use_lookup_table ? r.lookup_intervals : 0)}
        };
        if (r.potential_definition) {
            config.insert("potential_sha256", potentialHash);
            config.insert("potential_snapshot", potentialSnapshot);
            config.insert("potential_path", QFileInfo(get("potential")).absoluteFilePath());
            config.insert("potential_id", QString::fromStdString(r.potential_definition->id));
        }
        if (r.use_cuda) config.insert("precision_requested", precision);
        else config.insert("requested_workers", static_cast<qint64>(r.requested_workers));
        QString csvPath;
        if (r.interactive_mode) {
            if (get("trajectory-dir").trimmed().isEmpty()) fail("Empty --trajectory-dir");
            QDir dir(get("trajectory-dir"));
            if (!QDir().mkpath(dir.absolutePath())) fail("Cannot create trajectory directory");
            csvPath = dir.absoluteFilePath(id + QStringLiteral(".trajectory.csv"));
            config.insert("trajectory_requested", true);
        }
        started = true;
        event("simulation_started", config);
        if (!log_ok) fail("Cannot write JSONL");
        out << "Run started: " << QJsonDocument(config).toJson(QJsonDocument::Compact) << Qt::endl;
        auto stop = std::make_shared<std::stop_source>();
        SimulationWorker worker(r, stop);
        QJsonObject stats;
        int status = 1;
        struct Point {
            qulonglong step;
            double time;
            double mean;
        };
        std::vector<Point> points;
        if (r.interactive_mode) {
            QObject::connect(&worker, &SimulationWorker::progress_updated, &app,
                             [&](qulonglong step, qulonglong, double time, double mean, double) {
                                 points.push_back({step, time, mean});
                             });
        }
        QObject::connect(&worker, &SimulationWorker::profile_prepared, &app,
                         [&](const QString &backend, qulonglong intervals, double seconds) {
                             out << "Force backend: " << backend << "; lookup intervals: " << intervals <<
                                     "; preparation: " << seconds << " s" << Qt::endl;
                             event("potential_backend_prepared", {
                                       {"force_backend", backend}, {"lookup_intervals", static_cast<qint64>(intervals)},
                                       {"preparation_seconds", seconds}
                                   });
                         });
        QObject::connect(&worker, &SimulationWorker::statistics_ready, &app, [&](const QJsonObject &s) {
            stats = s;
            event("simulation_statistics", s);
            if (!s.value("available").toBool()) {
                out << "Velocity statistics unavailable" << Qt::endl;
                return;
            }
            auto line = [&](const char *label, const char *v, const char *se, const char *lo, const char *hi) {
                out << label << ": v = " << s.value(v).toDouble() << "; SE = " << s.value(se).toDouble()
                        << "; approx. 95% CI = [" << s.value(lo).toDouble() << ", " << s.value(hi).toDouble() << "]" <<
                        Qt::endl;
            };
            out.setRealNumberPrecision(10);
            out << "Measurement time: " << s.value("measurement_time").toDouble() << Qt::endl;
            line("Raw velocity", "mean_velocity", "velocity_standard_error", "velocity_ci95_lower",
                 "velocity_ci95_upper");
            if (s.value("control_variate_available").toBool()) {
                line("Control-variate velocity", "control_variate_velocity", "control_variate_standard_error",
                     "control_variate_ci95_lower", "control_variate_ci95_upper");
                out << "Thermal sample contribution: " << s.value("mean_thermal_velocity").toDouble() << Qt::endl;
            }
        });
        QObject::connect(&worker, &SimulationWorker::completed, &app,
                         [&](double v, double x, double seconds, double throughput, std::size_t workers) {
                             QJsonObject data{
                                 {"mean_velocity", v}, {"mean_x_final", x}, {"elapsed_seconds", seconds},
                                 {"throughput_million_updates_per_second", throughput}
                             };
                             if (!r.use_cuda) data.insert("workers_used", static_cast<qint64>(workers));
                             for (const auto &key: {"compute_backend", "cuda_device", "cuda_precision"})
                                 if (stats.
                                     contains(key))
                                     data.insert(key, stats.value(key));
                             event("simulation_completed", data);
                             status = 0;
                             out << "Completed: raw velocity = " << v << "; <x_final> = " << x << "; time = " << seconds
                                     << " s; throughput = " << throughput << " M updates/s" << Qt::endl;
                         });
        QObject::connect(&worker, &SimulationWorker::failed, &app, [&](const QString &message) {
            event("simulation_failed", {{"error", message}});
            err << message << Qt::endl;
        });
        worker.run();
        if (!log_ok) {
            err << "JSONL write failed" << Qt::endl;
            return 3;
        }
        if (status == 0 && r.interactive_mode) {
            auto save = [&]() -> QString {
                if (stats.value("cancelled").toBool()) return QStringLiteral("Run cancelled");
                if (points.empty()) return QStringLiteral("Solver emitted no trajectory points");
                QSaveFile file(csvPath);
                if (!file.open(QIODevice::WriteOnly)) return file.errorString();
                auto put = [&](const QByteArray &line) { return file.write(line) == line.size(); };
                if (!put("step,time,mean_x\n")) return file.errorString();
                qulonglong previous = 0;
                double lastTime = 0;
                for (const auto &pt: points) {
                    if (pt.step <= previous || pt.time <= lastTime || !std::isfinite(pt.time) || !
                        std::isfinite(pt.mean))
                        return QStringLiteral("Invalid trajectory point order or value");
                    const auto line = QByteArray::number(pt.step) + ',' + QByteArray::number(pt.time, 'g', 17)
                                      + ',' + QByteArray::number(pt.mean, 'g', 17) + '\n';
                    if (!put(line)) return file.errorString();
                    previous = pt.step;
                    lastTime = pt.time;
                }
                if (!file.commit()) return file.errorString();
                return {};
            };
            const auto error = save();
            if (!error.isEmpty()) {
                event("trajectory_failed", {{"error", error}});
                err << "Trajectory export failed: " << error << Qt::endl;
                return 4;
            }
            const QDir base(QFileInfo(log.fileName()).absolutePath());
            event("trajectory_saved", {
                      {"path", base.relativeFilePath(csvPath)},
                      {"format",QStringLiteral("csv")}, {"trajectory_schema_version", 1},
                      {"points", static_cast<qint64>(points.size())},
                      {"first_step", static_cast<qint64>(points.front().step)},
                      {"last_step", static_cast<qint64>(points.back().step)}
                  });
            if (!log_ok) {
                err << "JSONL write failed after CSV export: " << csvPath << Qt::endl;
                return 3;
            }
            out << "Trajectory: " << csvPath << Qt::endl;
        }
        return status;
    } catch (const std::exception &e) {
        if (started && log_ok) event("simulation_failed", {{"error", QString::fromUtf8(e.what())}});
        err << "Error: " << e.what() << Qt::endl;
        return 2;
    }
}
