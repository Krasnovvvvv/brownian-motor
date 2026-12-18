#ifndef BROWNIAN_MOTOR_SIMULATIONWORKER_H
#define BROWNIAN_MOTOR_SIMULATIONWORKER_H
#pragma once
// INERTIAL_EXPONENTIAL_V1
// INITIAL_POSITION_DISTRIBUTIONS_V1

#include "core/PotentialDefinition.h"
#include "core/DynamicsSettings.h"
#include "core/InitialPositionDistribution.h"
#include "modulations/ModulationSettings.h"

#include <QObject>
#include <QtGlobal>
#include <QJsonObject>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <optional>

struct SimulationRequest final {
    double v1{0.10};
    double v2{0.025};

    /*
    * Если definition отсутствует, используется
    * legacy BiharmonicProfile с v1/v2.
    *
    * Если definition присутствует, worker создаёт
    * ExpressionEvaluator из JSON profile.
    */
    std::optional<PotentialDefinition>
    potential_definition;

    PotentialParameterValues
    potential_parameter_values;

    double modulation_amplitude{1.0};
    double epsilon{0.10};
    double alpha{-1.0 / 3.0};

    double dt{1.0e-3};
    double total_time{100.0};

    std::size_t n_particles{2'000};
    std::size_t burn_in_steps{10'000};

    double x0{0.0};

    std::uint32_t seed{42u};
    std::size_t requested_workers{0};

    std::size_t batch_steps{3'500};
    std::size_t cancellation_check_steps{4'096};

    bool interactive_mode{false};
    bool use_cuda{false};
    bool cuda_double{false};

    /*
    * Approximate derivative evaluation for periodic
    * JSON potentials only.
    */
    bool use_lookup_table{false};

    std::size_t lookup_intervals{16'384};

    ModulationSettings modulation;

    InitialPositionDistribution initial_positions{};
    DynamicsSettings dynamics{};
};

class SimulationWorker final : public QObject {
    Q_OBJECT

public:
    explicit SimulationWorker(
        SimulationRequest request,
        std::shared_ptr<std::stop_source> cancellation_source,
        QObject *parent = nullptr
    );

public slots:
    void run();

signals:
    /*
     * Этот сигнал испускается только в interactive mode,
     * один раз на завершённый batch.
     */
    void progress_updated(
        qulonglong completed_steps,
        qulonglong total_steps,
        double time,
        double mean_x,
        double mean_velocity
    );

    void completed(
        double mean_velocity,
        double mean_x_final,
        double elapsed_seconds,
        double throughput,
        std::size_t workers
    );

    void failed(const QString &message);

    void finished();

    void profile_prepared(
        const QString &backend,
        qulonglong intervals,
        double preparation_seconds
    );

    void statistics_ready(
        const QJsonObject &statistics
    );

private:
    SimulationRequest request_;
    std::shared_ptr<std::stop_source> cancellation_source_;
};

#endif // BROWNIAN_MOTOR_SIMULATIONWORKER_H
