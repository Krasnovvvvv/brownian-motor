#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QSettings>
// INERTIAL_EXPONENTIAL_V1
// INITIAL_POSITION_DISTRIBUTIONS_V1
#include "gui/MainWindow.h"
#include "core/DynamicsJson.h"
#include "gui/DynamicsPanel.h"
#include "core/InitialPositionJson.h"
#include "gui/InitialPositionPanel.h"

#include <Qt>
#include <QtGlobal>
#include <QComboBox>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
#ifdef BM_CUDA
#include "solver/CudaBackend.h"
#endif
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QPixmap>
#include <QScrollArea>
#include <QSpinBox>
#include <QSizePolicy>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <QTextStream>
#include <QVBoxLayout>
#include <QWidget>
#include <QJsonDocument>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <exception>

#include "gui/CompactDoubleSpinBox.h"
#include "gui/SimulationWorker.h"
#include "gui/TrajectoryPlotWidget.h"

#include "core/PotentialConfigParser.h"
#include "gui/PotentialDropArea.h"
#include "gui/PotentialPreviewDialog.h"

#include "core/ExpressionEvaluator.h"
#include "core/PotentialDerivativeCheck.h"

#include "gui/ModulationPanel.h"

namespace {
    [[nodiscard]] QString format_elapsed_time(
        qint64 milliseconds
    ) {
        if (milliseconds < 0) {
            return QStringLiteral("--");
        }

        constexpr qint64 milliseconds_per_second = 1000;
        constexpr qint64 milliseconds_per_minute = 60'000;
        constexpr qint64 milliseconds_per_hour = 3'600'000;

        const qint64 hours =
                milliseconds / milliseconds_per_hour;

        const qint64 minutes =
                (milliseconds / milliseconds_per_minute) % 60;

        const qint64 seconds =
                (milliseconds / milliseconds_per_second) % 60;

        const qint64 remainder =
                milliseconds % milliseconds_per_second;

        const QString seconds_text =
                QStringLiteral("%1.%2 s")
                .arg(seconds)
                .arg(
                    remainder,
                    3,
                    10,
                    QLatin1Char('0')
                );

        if (hours > 0) {
            return QStringLiteral("%1 h %2 m %3")
                    .arg(hours)
                    .arg(minutes)
                    .arg(seconds_text);
        }

        if (minutes > 0) {
            return QStringLiteral("%1 m %2")
                    .arg(minutes)
                    .arg(seconds_text);
        }

        return seconds_text;
    }

    [[nodiscard]] QString format_elapsed_seconds(
        double seconds
    ) {
        const double milliseconds =
                seconds * 1000.0;

        if (
            !std::isfinite(milliseconds) ||
            milliseconds < 0.0 ||
            milliseconds >=
            static_cast<double>(
                std::numeric_limits<qint64>::max()
            )
        ) {
            return QStringLiteral("--");
        }

        return format_elapsed_time(
            static_cast<qint64>(
                std::llround(milliseconds)
            )
        );
    }

    [[nodiscard]] CompactDoubleSpinBox *make_double_spin_box(
        double minimum,
        double maximum,
        double value,
        int decimals,
        double step
    ) {
        auto *spin_box = new CompactDoubleSpinBox;

        spin_box->setRange(minimum, maximum);
        spin_box->setValue(value);
        spin_box->setDecimals(decimals);
        spin_box->setSingleStep(step);
        spin_box->setKeyboardTracking(false);

        return spin_box;
    }

    [[nodiscard]] QSpinBox *make_spin_box(
        int minimum,
        int maximum,
        int value,
        int step = 1
    ) {
        auto *spin_box = new QSpinBox;

        spin_box->setRange(minimum, maximum);
        spin_box->setValue(value);
        spin_box->setSingleStep(step);
        spin_box->setKeyboardTracking(false);

        return spin_box;
    }

    [[nodiscard]] QLabel *make_result_label() {
        auto *label = new QLabel{"—"};

        label->setTextInteractionFlags(
            Qt::TextSelectableByMouse
        );

        return label;
    }

    void configure_group_title(
        QGroupBox *group
    ) {
        group->setAlignment(
            Qt::AlignHCenter
        );

        group->setStyleSheet(
            "QGroupBox {"
            "    font-size: 11pt;"
            "    font-weight: bold;"
            "}"
        );
    }

    [[nodiscard]] QString format_velocity_with_se(
        double velocity,
        double standard_error
    ) {
        if (
            !std::isfinite(velocity) ||
            !std::isfinite(standard_error) ||
            standard_error < 0.0
        ) {
            return QStringLiteral("--");
        }

        /*
         * Общую степень выбираем по большей величине.
         * Это также корректно обрабатывает v = 0
         * и случаи SE > |v|.
         */
        const double reference =
                std::max(
                    std::abs(velocity),
                    standard_error
                );

        if (reference == 0.0) {
            return QStringLiteral(
                "(0.000000 \u00B1 0.000000)e+00"
            );
        }

        const QString scientific_reference =
                QString::number(
                    reference,
                    'e',
                    16
                );

        const int exponent_position =
                scientific_reference.indexOf(
                    QLatin1Char('e')
                );

        const double reference_mantissa =
                scientific_reference
                .left(exponent_position)
                .toDouble();

        const int exponent =
                scientific_reference
                .mid(exponent_position + 1)
                .toInt();

        /*
         * Нормализация без прямого вычисления 10^exponent.
         */
        const double velocity_mantissa =
                (velocity / reference) *
                reference_mantissa;

        const double error_mantissa =
                (standard_error / reference) *
                reference_mantissa;

        const QString exponent_sign =
                exponent < 0
                    ? QStringLiteral("-")
                    : QStringLiteral("+");

        const QString exponent_digits =
                QStringLiteral("%1")
                .arg(
                    std::abs(exponent),
                    2,
                    10,
                    QLatin1Char('0')
                );

        return QStringLiteral(
                    "(%1 \u00B1 %2)e%3%4"
                )
                .arg(
                    velocity_mantissa,
                    0,
                    'f',
                    6
                )
                .arg(
                    error_mantissa,
                    0,
                    'f',
                    6
                )
                .arg(exponent_sign)
                .arg(exponent_digits);
    }
} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow{parent} {
    setMinimumSize(1100, 600);

    create_interface_();
    connect_controls_();
    use_builtin_potential_();

    trajectory_dialog_ = new QDialog{nullptr};

    trajectory_dialog_->setWindowFlags(
        Qt::Window |
        Qt::WindowTitleHint |
        Qt::WindowSystemMenuHint |
        Qt::WindowMinimizeButtonHint |
        Qt::WindowMaximizeButtonHint |
        Qt::WindowCloseButtonHint
    );

    trajectory_dialog_->setWindowTitle(
        "Mean position trajectory"
    );

    trajectory_dialog_->setModal(false);
    trajectory_dialog_->resize(900, 540);

    trajectory_dialog_->installEventFilter(this);

    auto *trajectory_layout =
            new QHBoxLayout{trajectory_dialog_};

    trajectory_layout->setContentsMargins(
        10,
        10,
        10,
        10
    );

    trajectory_layout->setSpacing(10);

    trajectory_plot_ = new TrajectoryPlotWidget{
        trajectory_dialog_
    };

    auto *analysis_panel = new QWidget{
        trajectory_dialog_
    };

    analysis_panel->setFixedWidth(250);

    auto *analysis_layout = new QVBoxLayout{
        analysis_panel
    };

    analysis_layout->setContentsMargins(
        0,
        0,
        0,
        0
    );

    analysis_layout->setSpacing(10);

    auto *trend_group = new QGroupBox{
        "Trend analysis",
        analysis_panel
    };

    trend_group->setAlignment(
        Qt::AlignHCenter
    );

    auto *trend_layout = new QVBoxLayout{
        trend_group
    };

    trend_layout->setContentsMargins(
        10,
        12,
        10,
        10
    );

    trend_layout->setSpacing(8);

    select_trend_button_ = new QPushButton{
        "Select trend start",
        trend_group
    };

    select_trend_button_->setToolTip(
        "Choose the first point used for the linear "
        "regression after the simulation has completed."
    );

    clear_trend_button_ = new QPushButton{
        "Clear trend",
        trend_group
    };

    highlight_trend_range_check_ = new QCheckBox{
        "Highlight trend range",
        trend_group
    };

    highlight_trend_range_check_->setChecked(true);

    highlight_trend_range_check_->setToolTip(
        "Show a subtle yellow background over the "
        "trajectory range used for the linear trend."
    );

    clear_trend_button_->setToolTip(
        "Remove the selected trend or cancel "
        "point selection."
    );

    trend_info_label_ = new QLabel{
        "Trend: available after simulation completes",
        trend_group
    };

    trend_info_label_->setWordWrap(true);

    trend_info_label_->setMinimumHeight(84);

    trend_info_label_->setAlignment(
        Qt::AlignLeft | Qt::AlignTop
    );

    trend_layout->addWidget(
        select_trend_button_
    );

    trend_layout->addWidget(
        clear_trend_button_
    );

    trend_layout->addWidget(
        highlight_trend_range_check_
    );

    trend_layout->addWidget(
        trend_info_label_
    );

    auto *burn_in_group = new QGroupBox{
        "Burn-in validation",
        analysis_panel
    };

    burn_in_group->setAlignment(
        Qt::AlignHCenter
    );

    auto *burn_in_layout = new QVBoxLayout{
        burn_in_group
    };

    burn_in_layout->setContentsMargins(
        10,
        12,
        10,
        10
    );

    burn_in_layout->setSpacing(8);

    burn_in_tolerance_spin_ = make_spin_box(
        5,
        50,
        25,
        5
    );

    burn_in_tolerance_spin_->setSuffix("%");

    burn_in_tolerance_spin_->setToolTip(
        "Maximum allowed relative difference "
        "between early and late tail velocities."
    );

    auto *tolerance_form = new QFormLayout;

    tolerance_form->setContentsMargins(
        0,
        0,
        0,
        0
    );

    tolerance_form->addRow(
        "Velocity tolerance:",
        burn_in_tolerance_spin_
    );

    validate_burn_in_button_ = new QPushButton{
        "Validate burn-in",
        burn_in_group
    };

    validate_burn_in_button_->setToolTip(
        "Find the earliest trajectory segment "
        "whose early and late velocities agree "
        "within the selected tolerance."
    );

    clear_burn_in_button_ = new QPushButton{
        "Clear validation",
        burn_in_group
    };

    clear_burn_in_button_->setToolTip(
        "Remove the burn-in recommendation "
        "and graph marker."
    );

    burn_in_info_label_ = new QLabel{
        "Burn-in: not validated",
        burn_in_group
    };

    burn_in_info_label_->setWordWrap(true);

    burn_in_info_label_->setMinimumHeight(152);

    burn_in_info_label_->setAlignment(
        Qt::AlignLeft | Qt::AlignTop
    );

    burn_in_layout->addLayout(
        tolerance_form
    );

    burn_in_layout->addWidget(
        validate_burn_in_button_
    );

    burn_in_layout->addWidget(
        clear_burn_in_button_
    );

    burn_in_layout->addWidget(
        burn_in_info_label_
    );

    export_button_ = new QPushButton{
        "Export...",
        analysis_panel
    };

    export_button_->setToolTip(
        "Export trajectory data as CSV or save "
        "the graph as PNG or JPG."
    );

    analysis_layout->addWidget(
        trend_group
    );

    analysis_layout->addWidget(
        burn_in_group
    );

    analysis_layout->addWidget(
        export_button_
    );

    analysis_layout->addStretch(1);

    trajectory_layout->addWidget(
        trajectory_plot_,
        1
    );

    trajectory_layout->addWidget(
        analysis_panel
    );

    connect(
        select_trend_button_,
        &QPushButton::clicked,
        this,
        [this] {
            begin_trend_selection_();
        }
    );

    connect(
        clear_trend_button_,
        &QPushButton::clicked,
        this,
        [this] {
            clear_trend_();
        }
    );

    connect(
        highlight_trend_range_check_,
        &QCheckBox::toggled,
        this,
        [this](bool checked) {
            if (!trajectory_plot_) {
                return;
            }

            trajectory_plot_->set_trend_range_highlight_visible(
                checked
            );
        }
    );

    connect(
        validate_burn_in_button_,
        &QPushButton::clicked,
        this,
        [this] {
            validate_burn_in_();
        }
    );

    connect(
        clear_burn_in_button_,
        &QPushButton::clicked,
        this,
        [this] {
            clear_burn_in_validation_();
        }
    );

    connect(
        export_button_,
        &QPushButton::clicked,
        this,
        [this] {
            export_trajectory_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::point_count_changed,
        this,
        [this](std::size_t) {
            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::trend_selection_requested,
        this,
        [this] {
            select_trend_button_->setText(
                "Click a point on graph..."
            );

            trend_info_label_->setText(
                "Trend: click the first point "
                "of the regression range"
            );

            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::trend_changed,
        this,
        [this](
    double start_time,
    double intercept,
    double slope,
    double r_squared
) {
            //Q_UNUSED(intercept);

            select_trend_button_->setText(
                "Select trend start"
            );

            trend_info_label_->setText(
                QString{
                    "Trend fitted from:\n"
                    "t₀ = %1\n"
                    "v = %2\n"
                    "R² = %3"
                }
                .arg(start_time, 0, 'g', 6)
                .arg(slope, 0, 'e', 4)
                .arg(r_squared, 0, 'f', 4)
            );

            log_experiment_event_(
                "trend_fitted",
                QJsonObject{
                    {
                        "start_time",
                        start_time
                    },
                    {
                        "intercept",
                        intercept
                    },
                    {
                        "slope",
                        slope
                    },
                    {
                        "r_squared",
                        r_squared
                    },
                    {
                        "trajectory_points",
                        static_cast<qint64>(
                            trajectory_plot_->point_count()
                        )
                    }
                }
            );
            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::trend_cleared,
        this,
        [this] {
            select_trend_button_->setText(
                "Select trend start"
            );

            if (simulation_completed_) {
                trend_info_label_->setText(
                    "Trend: not calculated"
                );
            } else {
                trend_info_label_->setText(
                    "Trend: available after "
                    "simulation completes"
                );
            }

            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::trend_selection_failed,
        this,
        [this](const QString &message) {
            select_trend_button_->setText(
                "Select trend start"
            );

            QMessageBox::information(
                trajectory_dialog_,
                "Trend selection",
                message
            );

            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::burn_in_validation_changed,
        this,
        [this](
    bool stable,
    std::size_t recommended_steps,
    double start_time,
    double early_velocity,
    double late_velocity,
    double tail_velocity,
    double relative_difference,
    double tail_r_squared,
    double tolerance
) {
            log_experiment_event_(
                stable
                    ? "burn_in_validated"
                    : "burn_in_inconclusive",
                QJsonObject{
                    {
                        "stable",
                        stable
                    },
                    {
                        "tolerance_percent",
                        100.0 * tolerance
                    },

                    {
                        "trajectory_points",
                        static_cast<qint64>(
                            trajectory_plot_->point_count()
                        )
                    },

                    {
                        "recommended_burn_in_steps",
                        static_cast<qint64>(
                            recommended_steps
                        )
                    },
                    {
                        "start_time",
                        start_time
                    },
                    {
                        "early_velocity",
                        early_velocity
                    },
                    {
                        "late_velocity",
                        late_velocity
                    },
                    {
                        "tail_velocity",
                        tail_velocity
                    },
                    {
                        "velocity_difference_percent",
                        100.0 * relative_difference
                    },
                    {
                        "tail_r_squared",
                        tail_r_squared
                    }
                }
            );
            if (!stable) {
                const QString tolerance_text = QString{
                    "%1%"
                }.arg(
                    100.0 * tolerance,
                    0,
                    'f',
                    1
                );

                burn_in_info_label_->setText(
                    QString{
                        "Burn-in: inconclusive\n"
                        "No stable tail found at %1 "
                        "velocity tolerance.\n"
                        "Increase tolerance, total time, "
                        "or particle count."
                    }.arg(tolerance_text)
                );

                update_plot_tools_();
                return;
            }

            burn_in_info_label_->setText(
                QString{
                    "Burn-in: stable\n"
                    "Start: t = %1\n"
                    "Steps: %2\n"
                    "Early velocity: %3\n"
                    "Late velocity: %4\n"
                    "Tail velocity: %5\n"
                    "Difference: %6\n"
                    "Tail fit R²: %7"
                }
                .arg(start_time, 0, 'g', 8)
                .arg(
                    static_cast<qulonglong>(
                        recommended_steps
                    )
                )
                .arg(early_velocity, 0, 'e', 4)
                .arg(late_velocity, 0, 'e', 4)
                .arg(tail_velocity, 0, 'e', 4)
                .arg(
                    QString{"%1%"}
                    .arg(
                        100.0 * relative_difference,
                        0,
                        'f',
                        2
                    )
                )
                .arg(tail_r_squared, 0, 'f', 4)
            );

            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::burn_in_validation_cleared,
        this,
        [this] {
            burn_in_info_label_->setText(
                "Burn-in: not validated"
            );

            update_plot_tools_();
        }
    );

    connect(
        trajectory_plot_,
        &TrajectoryPlotWidget::burn_in_validation_failed,
        this,
        [this](const QString &message) {
            QMessageBox::information(
                trajectory_dialog_,
                "Burn-in validation",
                message
            );

            update_plot_tools_();
        }
    );

    update_show_graph_button_();
    update_plot_tools_();

    elapsed_timer_.setInterval(250);

    connect(
        &elapsed_timer_,
        &QTimer::timeout,
        this,
        [this] {
            update_elapsed_time_();
        }
    );

    setWindowTitle("Brownian Motor");

    resize(980, 680);

    append_log_(
        "Ready. Fast mode is optimized for final calculations. "
        "Interactive mode provides real progress and live observables."
    );

    log_experiment_event_(
        "application_started",
        QJsonObject{
            {
                "log_file",
                experiment_logger_.log_file_path()
            }
        }
    );

    append_log_(
        QString{
            "Experiment log: %1"
        }.arg(
            experiment_logger_.log_file_path()
        )
    );
}

MainWindow::~MainWindow() {
    if (cancellation_source_) {
        cancellation_source_->request_stop();
    }

    if (simulation_thread_) {
        simulation_thread_->quit();
        simulation_thread_->wait();
    }

    delete trajectory_dialog_;
    trajectory_dialog_ = nullptr;
}

void MainWindow::create_interface_() {
    auto *central_widget = new QWidget{this};
    setCentralWidget(central_widget);

    auto *root_layout = new QVBoxLayout{central_widget};

    auto *parameters_layout = new QHBoxLayout;
    root_layout->addLayout(parameters_layout);

    auto *potential_group = new QGroupBox{
        "Potential",
        central_widget
    };

    configure_group_title(
        potential_group
    );

    auto *potential_layout = new QVBoxLayout{
        potential_group
    };

    potential_layout->setContentsMargins(
        8,
        12,
        8,
        8
    );

    potential_layout->setSpacing(6);

    auto *potential_buttons_layout =
            new QHBoxLayout;

    open_potential_button_ = new QPushButton{
        "Open potential...",
        potential_group
    };

    builtin_potential_button_ = new QPushButton{
        "Use built-in",
        potential_group
    };

    show_potential_button_ = new QPushButton{
        "Show",
        potential_group
    };

    show_potential_button_->setEnabled(false);
    show_potential_button_->setToolTip(
        "Show one period of the loaded potential "
        "using the current parameter values."
    );

    potential_buttons_layout->addWidget(
        open_potential_button_
    );

    potential_buttons_layout->addWidget(
        builtin_potential_button_
    );

    potential_buttons_layout->addWidget(
        show_potential_button_
    );

    potential_drop_area_ =
            new PotentialDropArea{
                potential_group
            };

    potential_info_label_ = new QLabel{
        "Potential is not selected",
        potential_group
    };

    potential_info_label_->setWordWrap(
        true
    );

    potential_info_label_->setMinimumHeight(
        36
    );

    lookup_table_check_ = new QCheckBox{
        "Approximate force",
        potential_group
    };

    lookup_table_check_->setChecked(false);

    lookup_table_check_->setToolTip(
        "Use a precomputed spatial derivative table. "
        "Available for loaded periodic potentials only. "
        "Piecewise profiles use separate tables for each segment. "
        "Nonlinear derivatives may have interpolation error."
    );

    potential_parameters_scroll_ =
            new QScrollArea{
                potential_group
            };

    potential_parameters_scroll_->
            setWidgetResizable(true);

    potential_parameters_scroll_->
            setFrameShape(
                QFrame::NoFrame
            );

    potential_parameters_scroll_->
            setHorizontalScrollBarPolicy(
                Qt::ScrollBarAlwaysOff
            );

    potential_parameters_scroll_->
            setVerticalScrollBarPolicy(
                Qt::ScrollBarAsNeeded
            );

    potential_parameters_scroll_->
            setMinimumHeight(70);

    auto *potential_parameters_content =
            new QWidget{
                potential_parameters_scroll_
            };

    potential_parameters_form_ =
            new QFormLayout{
                potential_parameters_content
            };

    potential_parameters_form_->
            setContentsMargins(
                2,
                2,
                8,
                2
            );

    potential_parameters_form_->
            setVerticalSpacing(6);

    potential_parameters_form_->
            setRowWrapPolicy(
                QFormLayout::WrapLongRows
            );

    potential_parameters_form_->
            setSizeConstraint(
                QLayout::SetMinAndMaxSize
            );

    potential_parameters_scroll_->
            setWidget(
                potential_parameters_content
            );

    potential_layout->addLayout(
        potential_buttons_layout
    );

    potential_layout->addWidget(
        potential_drop_area_
    );

    potential_layout->addWidget(
        potential_info_label_
    );

    potential_layout->addWidget(
        lookup_table_check_
    );

    potential_layout->addWidget(
        potential_parameters_scroll_,
        1
    );

    parameters_layout->addWidget(
        potential_group,
        1
    );

    auto *modulation_group = new QGroupBox(
        "Modulation",
        central_widget
    );

    configure_group_title(modulation_group);

    auto *modulation_layout =
            new QVBoxLayout(modulation_group);

    modulation_layout->setContentsMargins(
        8, 12, 8, 8
    );

    modulation_layout->setSpacing(6);

    modulation_panel_ =
            new ModulationPanel(modulation_group);

    modulation_layout->addWidget(
        modulation_panel_
    );

    parameters_layout->addWidget(
        modulation_group,
        1
    );

    simulation_group_ = new QGroupBox(
        "Simulation",
        central_widget
    );

    // Сохраняем прежнее локальное имя для остального кода.
    auto *simulation_group =
            simulation_group_;

    simulation_group_->installEventFilter(
        this
    );
    configure_group_title(simulation_group);
    auto *simulation_group_layout = new QVBoxLayout{
        simulation_group
    };

    simulation_group_layout->setContentsMargins(
        8,
        10,
        8,
        8
    );

    simulation_group_layout->setSpacing(0);

    auto *simulation_scroll_area = new QScrollArea{
        simulation_group
    };

    simulation_scroll_area->setWidgetResizable(true);

    simulation_scroll_area->setFrameShape(
        QFrame::NoFrame
    );

    simulation_scroll_area->setHorizontalScrollBarPolicy(
        Qt::ScrollBarAlwaysOff
    );

    simulation_scroll_area->setVerticalScrollBarPolicy(
        Qt::ScrollBarAsNeeded
    );

    auto *simulation_content = new QWidget{
        simulation_scroll_area
    };

    auto *simulation_fields_layout = new QVBoxLayout{
        simulation_content
    };

    simulation_fields_layout->setContentsMargins(
        4,
        2,
        8,
        2
    );

    simulation_fields_layout->setSpacing(6);

    const auto make_simulation_subgroup = [&]() {
        auto *subgroup = new QGroupBox{
            simulation_content
        };

        subgroup->setFlat(false);

        auto *form = new QFormLayout{
            subgroup
        };

        form->setContentsMargins(8, 6, 8, 6);
        form->setHorizontalSpacing(10);
        form->setVerticalSpacing(5);
        form->setRowWrapPolicy(QFormLayout::DontWrapRows);
        form->setFieldGrowthPolicy(
            QFormLayout::AllNonFixedFieldsGrow
        );

        simulation_fields_layout->addWidget(subgroup);

        return form;
    };

    dt_spin_ = make_double_spin_box(
        1.0e-8,
        1.0,
        0.001,
        10,
        1.0e-4
    );

    total_time_spin_ = make_double_spin_box(
        1.0e-6,
        1'000'000.0,
        100.0,
        6,
        10.0
    );

    particles_spin_ = make_spin_box(
        1,
        10'000'000,
        2'000,
        1'000
    );

    burn_in_spin_ = make_spin_box(
        0,
        2'000'000'000,
        10'000,
        1'000
    );

    x0_spin_ = make_double_spin_box(
        -1.0e6,
        1.0e6,
        0.0,
        8,
        0.01
    );

    x0_spin_->setToolTip(
        "Initial coordinate x₀ used for every "
        "particle of the ensemble at t = 0."
    );

    seed_spin_ = make_spin_box(
        0,
        2'147'483'647,
        42
    );

    const std::size_t hardware_threads =
            std::max(
                std::size_t{1},
                static_cast<std::size_t>(
                    std::thread::hardware_concurrency()
                )
            );

    workers_spin_ = make_spin_box(
        0,
        static_cast<int>(hardware_threads),
        0
    );

    workers_spin_->setSpecialValueText(
        QString{
            "Auto (%1)"
        }.arg(
            static_cast<qulonglong>(
                hardware_threads
            )
        )
    );

    mode_combo_ = new QComboBox{
        simulation_content
    };

    mode_combo_->setSizeAdjustPolicy(
        QComboBox::AdjustToMinimumContentsLengthWithIcon
    );

    mode_combo_->setMinimumContentsLength(8);

    mode_combo_->addItem(
        "Fast: final result only",
        false
    );

    mode_combo_->addItem(
        "Interactive: progress and live data",
        true
    );

    mode_combo_->setToolTip(
        "Fast mode avoids intermediate ensemble reductions. "
        "Interactive mode calculates in batches and provides "
        "real progress updates."
    );

    /*
 * Поля должны помещаться в доступную ширину
 * viewport, а не растягивать содержимое
 * по ширине длинного текста или чисел.
 */
    const std::array<QWidget *, 8> simulation_fields{
        mode_combo_,
        seed_spin_,
        workers_spin_,
        total_time_spin_,
        dt_spin_,
        burn_in_spin_,
        particles_spin_,
        x0_spin_
    };

    for (QWidget *field: simulation_fields) {
        field->setMinimumWidth(0);

        QSizePolicy policy = field->sizePolicy();

        policy.setHorizontalPolicy(
            QSizePolicy::Ignored
        );

        field->setSizePolicy(policy);
    }

    auto *execution_form = make_simulation_subgroup();

    execution_form->addRow("Mode", mode_combo_);

    dynamics_panel_ = new DynamicsPanel{simulation_content};
    execution_form->addRow(dynamics_panel_);
    execution_form->addRow("Seed", seed_spin_);
    auto *device_form = execution_form;
    compute_device_combo_ = new QComboBox;
    compute_device_combo_->addItem("CPU", false);
    compute_device_combo_->addItem("GPU", true);
    precision_combo_ = new QComboBox;
    precision_combo_->addItem("float", false);
    precision_combo_->addItem("double", true);
    precision_combo_->setToolTip("float uses mixed FP32/FP64; double uses FP64.");
    auto *gpu = qobject_cast<QStandardItemModel *>(compute_device_combo_->model())->item(1);
    gpu->setEnabled(false);
#ifdef BM_CUDA
    try {
        gpu->setToolTip(QString::fromStdString(bm_cuda::device()));
        gpu->setEnabled(true);
    } catch (const std::exception &e) {
        gpu->setToolTip(QString::fromUtf8(e.what()));
    }
#else
    gpu->setToolTip("This build has no CUDA support.");
#endif
    QString cpu_name;
#ifdef Q_OS_WIN
    const QSettings cpu_info(
        QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
        QSettings::NativeFormat);
    cpu_name = cpu_info.value(QStringLiteral("ProcessorNameString")).toString().simplified();
#endif
    compute_device_combo_->setItemData(0, cpu_name.isEmpty()
                                              ? QStringLiteral("CPU model unavailable")
                                              : cpu_name, Qt::ToolTipRole);
    const auto refresh_device_tooltip = [this] {
        compute_device_combo_->setToolTip(
            compute_device_combo_->currentData(Qt::ToolTipRole).toString());
    };
    connect(compute_device_combo_, &QComboBox::currentIndexChanged,
            this, refresh_device_tooltip);
    refresh_device_tooltip();
    device_form->addRow("Compute device", compute_device_combo_);
    device_form->addRow("Workers", workers_spin_);
    device_form->addRow("Precision", precision_combo_);
    device_form->setRowVisible(precision_combo_, false);
    connect(compute_device_combo_, &QComboBox::currentIndexChanged, this, [this, device_form] {
        const bool gpu_selected = compute_device_combo_->currentData().toBool();
        device_form->setRowVisible(workers_spin_, !gpu_selected);
        device_form->setRowVisible(precision_combo_, gpu_selected);
        update_potential_controls_(false);
    });
    connect(lookup_table_check_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!compute_device_combo_->currentData().toBool()) cpu_approximate_force_ = checked;
    });

    auto *timing_form = make_simulation_subgroup();

    timing_form->addRow("Total time", total_time_spin_);
    timing_form->addRow("dt", dt_spin_);
    timing_form->addRow("Burn-in steps", burn_in_spin_);

    auto *ensemble_form = make_simulation_subgroup();

    ensemble_form->addRow("Particles", particles_spin_);
    initial_position_panel_ = new InitialPositionPanel{
        x0_spin_,
        simulation_content
    };

    ensemble_form->addRow(initial_position_panel_);

    // Keep input fields aligned across the three separate forms.
    const std::array<QFormLayout *, 5> subgroup_forms{
        execution_form,
        timing_form,
        ensemble_form,
        dynamics_panel_->form_layout(),
        initial_position_panel_->form_layout()
    };

    int label_width = 0;

    for (QFormLayout *form: subgroup_forms) {
        for (int row = 0; row < form->rowCount(); ++row) {
            QLayoutItem *item = form->itemAt(
                row,
                QFormLayout::LabelRole
            );

            if (item && item->widget()) {
                label_width = std::max(
                    label_width,
                    item->widget()->sizeHint().width()
                );
            }
        }
    }

    for (QFormLayout *form: subgroup_forms) {
        for (int row = 0; row < form->rowCount(); ++row) {
            QLayoutItem *item = form->itemAt(
                row,
                QFormLayout::LabelRole
            );

            if (item && item->widget()) {
                item->widget()->setMinimumWidth(label_width);
            }
        }
    }

    simulation_fields_layout->addStretch(1);

    simulation_scroll_area->setWidget(
        simulation_content
    );

    simulation_group_layout->addWidget(
        simulation_scroll_area
    );


    parameters_layout->addWidget(
        simulation_group, 1
    );

    constexpr int parameter_group_height = 300;

    potential_group->setFixedHeight(
        parameter_group_height
    );

    modulation_group->setFixedHeight(
        parameter_group_height
    );

    simulation_group->setFixedHeight(
        parameter_group_height
    );

    auto *controls_layout = new QHBoxLayout;

    run_button_ = new QPushButton{"Run simulation"};
    cancel_button_ = new QPushButton{"Cancel"};

    show_graph_button_ = new QPushButton{"Show graph"};
    show_graph_button_->setEnabled(false);

    progress_bar_ = new QProgressBar;
    progress_bar_->setFixedWidth(210);
    progress_bar_->setVisible(false);

    elapsed_live_label_ = new QLabel{"Elapsed: —"};
    elapsed_live_label_->setMinimumWidth(220);

    cancel_button_->setEnabled(false);

    status_label_ = new QLabel{"Ready"};
    status_label_->setFrameStyle(
        QFrame::Panel | QFrame::Sunken
    );
    status_label_->setWordWrap(false);

    status_label_->setAlignment(
        Qt::AlignLeft |
        Qt::AlignVCenter
    );

    controls_layout->setContentsMargins(
        0, 0, 0, 0
    );

    controls_layout->addWidget(
        run_button_
    );

    controls_layout->addWidget(
        cancel_button_
    );

    controls_layout->addWidget(
        show_graph_button_
    );

    controls_layout->addWidget(
        progress_bar_
    );

    controls_layout->addWidget(
        elapsed_live_label_
    );

    // Всё свободное место — перед статусом.
    controls_layout->addStretch(1);

    controls_layout->addWidget(
        status_label_
    );

    root_layout->addLayout(
        controls_layout
    );

    auto *results_group = new QGroupBox{"Result"};
    auto *results_layout = new QGridLayout{results_group};

    velocity_value_label_ = make_result_label();
    final_x_value_label_ = make_result_label();
    elapsed_value_label_ = make_result_label();
    throughput_value_label_ = make_result_label();
    workers_value_label_ = make_result_label();

    results_layout->addWidget(
        new QLabel(
            QStringLiteral(
                "Speed (CV \u00B1 SE)"
            )
        ),
        0,
        0
    );
    results_layout->addWidget(
        velocity_value_label_, 0, 1
    );

    velocity_value_label_->setToolTip(
        "Control-variate estimate of the mean velocity "
        "plus/minus one standard error (SE). "
        "This is not a 95% confidence interval."
    );

    results_layout->addWidget(
        new QLabel{"<x_final>:"}, 1, 0
    );
    results_layout->addWidget(
        final_x_value_label_, 1, 1
    );

    results_layout->addWidget(
        new QLabel{"Elapsed time:"}, 0, 2
    );
    results_layout->addWidget(
        elapsed_value_label_, 0, 3
    );

    results_layout->addWidget(
        new QLabel{"Throughput:"}, 1, 2
    );
    results_layout->addWidget(
        throughput_value_label_, 1, 3
    );

    results_layout->addWidget(
        new QLabel{"Workers used:"}, 2, 0
    );
    results_layout->addWidget(
        workers_value_label_, 2, 1
    );

    root_layout->addWidget(results_group);

    auto *log_group = new QGroupBox(
        "Log",
        central_widget
    );

    auto *log_layout =
            new QVBoxLayout(log_group);

    log_layout->setContentsMargins(
        8, 12, 8, 8
    );

    log_layout->setSpacing(4);

    log_output_ = new QPlainTextEdit(
        log_group
    );

    log_output_->setReadOnly(true);
    log_output_->setMaximumBlockCount(1000);

    // Текстовое окно занимает свободное пространство.
    log_layout->addWidget(
        log_output_,
        1
    );

    // Нижняя строка с кнопкой справа.
    auto *log_toolbar = new QHBoxLayout;

    log_toolbar->setContentsMargins(
        0, 0, 0, 0
    );

    log_toolbar->addStretch(1);

    auto *clear_log_button = new QPushButton(
        "Clear",
        log_group
    );

    clear_log_button->setToolTip(
        "Clear the visible log. "
        "The experiment log file is not modified."
    );

    clear_log_button->setAutoDefault(false);
    clear_log_button->setDefault(false);

    log_toolbar->addWidget(
        clear_log_button
    );

    log_layout->addLayout(
        log_toolbar
    );

    connect(
        clear_log_button,
        &QPushButton::clicked,
        log_output_,
        &QPlainTextEdit::clear
    );

    root_layout->addWidget(
        log_group,
        1
    );


    QTimer::singleShot(
        0,
        this,
        [this] {
            if (
                simulation_group_ &&
                status_label_
            ) {
                status_label_->setFixedWidth(
                    simulation_group_->width()
                );
            }
        }
    );
}

void MainWindow::connect_controls_() {
    connect(
        run_button_,
        &QPushButton::clicked,
        this,
        [this] {
            start_simulation_();
        }
    );

    connect(
        cancel_button_,
        &QPushButton::clicked,
        this,
        [this] {
            cancel_simulation_();
        }
    );

    connect(
        show_graph_button_,
        &QPushButton::clicked,
        this,
        [this] {
            show_trajectory_window_();
        }
    );

    connect(
        mode_combo_,
        QOverload<int>::of(
            &QComboBox::currentIndexChanged
        ),
        this,
        [this](int) {
            update_show_graph_button_();
        }
    );

    connect(
        open_potential_button_,
        &QPushButton::clicked,
        this,
        [this] {
            const QString file_name =
                    QFileDialog::getOpenFileName(
                        this,
                        "Open potential configuration",
                        QDir::homePath(),
                        "Potential configuration "
                        "(*.bmpotential *.json)"
                    );

            if (!file_name.isEmpty()) {
                load_potential_file_(
                    file_name
                );
            }
        }
    );

    connect(
        builtin_potential_button_,
        &QPushButton::clicked,
        this,
        [this] {
            use_builtin_potential_();
        }
    );

    connect(
        show_potential_button_,
        &QPushButton::clicked,
        this,
        [this] {
            show_potential_window_();
        }
    );

    connect(
        potential_drop_area_,
        &PotentialDropArea::file_dropped,
        this,
        [this](const QString &file_name) {
            load_potential_file_(
                file_name
            );
        }
    );
}

SimulationRequest MainWindow::request_from_controls_() const {
    const bool interactive_mode =
            mode_combo_->currentData().toBool();

    return SimulationRequest{
        .v1 =
        active_potential_definition_
            ? 0.0
            : potential_parameter_spins_
            .value("V1")
            ->value(),

        .v2 =
        active_potential_definition_
            ? 0.0
            : potential_parameter_spins_
            .value("V2")
            ->value(),

        .potential_definition =
        active_potential_definition_,

        .potential_parameter_values =
        potential_values_from_controls_(),

        .dt = dt_spin_->value(),
        .total_time = total_time_spin_->value(),

        .n_particles = static_cast<std::size_t>(
            particles_spin_->value()
        ),

        .burn_in_steps = static_cast<std::size_t>(
            burn_in_spin_->value()
        ),

        .x0 = x0_spin_->value(),

        .seed = static_cast<std::uint32_t>(
            seed_spin_->value()
        ),

        .requested_workers = static_cast<std::size_t>(
            workers_spin_->value()
        ),

        .batch_steps = 3'500,
        .cancellation_check_steps = 4'096,
        .interactive_mode = interactive_mode,
        .use_cuda = compute_device_combo_->currentData().toBool(),
        .cuda_double = precision_combo_->currentData().toBool(),
        .use_lookup_table = active_potential_definition_ && active_potential_definition_->profile.periodic
                            && (compute_device_combo_->currentData().toBool() || cpu_approximate_force_),

        .lookup_intervals = 16'384,

        .modulation = modulation_panel_->settings(),
        .initial_positions = initial_position_panel_->settings(),
        .dynamics = dynamics_panel_->settings()
    };
}

bool MainWindow::validate_request_(
    const SimulationRequest &request,
    QString &error_message
) const {
    try {
        request.initial_positions.validate(request.x0);
        request.dynamics.validate();
    } catch (const std::exception &exception) {
        error_message = QString::fromUtf8(exception.what());
        return false;
    }

    if (request.dt <= 0.0) {
        error_message = "dt must be greater than zero.";
        return false;
    }

    if (request.total_time <= 0.0) {
        error_message = "Total time must be greater than zero.";
        return false;
    }

    const std::size_t total_steps =
            static_cast<std::size_t>(
                request.total_time / request.dt
            );

    if (total_steps == 0) {
        error_message =
                "Total time / dt must produce at least one physical step.";
        return false;
    }

    if (request.burn_in_steps >= total_steps) {
        error_message = QString{
                    "Burn-in steps (%1) must be smaller than the "
                    "total number of physical steps (%2)."
                }
                .arg(
                    static_cast<qulonglong>(
                        request.burn_in_steps
                    )
                )
                .arg(
                    static_cast<qulonglong>(
                        total_steps
                    )
                );

        return false;
    }

    try {
        request.modulation.validate();
    } catch (const std::exception &exception) {
        error_message = QString::fromUtf8(
            exception.what()
        );

        return false;
    }

    return true;
}

void MainWindow::update_elapsed_time_() {
    if (!elapsed_clock_.isValid()) {
        elapsed_live_label_->setText(
            "Elapsed: --"
        );

        return;
    }

    elapsed_live_label_->setText(
        QStringLiteral("Elapsed: %1")
        .arg(
            format_elapsed_time(
                elapsed_clock_.elapsed()
            )
        )
    );
}

void MainWindow::start_simulation_() {
    if (simulation_thread_) {
        return;
    }

    if (
        potential_state_ !=
        PotentialState::Ready
    ) {
        append_log_(
            "Simulation blocked: select a valid "
            "potential or use the built-in profile."
        );

        return;
    }

    const SimulationRequest request =
            request_from_controls_();

    QString validation_error;

    if (!validate_request_(request, validation_error)) {
        QMessageBox::warning(
            this,
            "Invalid simulation parameters",
            validation_error
        );

        append_log_(
            QString{"Start rejected: %1"}
            .arg(validation_error)
        );

        return;
    }

    if (request.potential_definition) {
        try {
            const ExpressionEvaluator evaluator{
                *request.potential_definition,
                request.potential_parameter_values
            };

            const auto derivative_error =
                    check_potential_derivative(
                        *request.potential_definition,
                        evaluator
                    );

            if (derivative_error) {
                const QString message =
                        QString::fromStdString(
                            *derivative_error
                        );

                append_log_(
                    QString{
                        "Simulation start rejected: %1"
                    }.arg(message)
                );

                QMessageBox::warning(
                    this,
                    "Potential validation failed",
                    message
                );

                return;
            }
        } catch (
            const std::exception &exception
        ) {
            const QString message =
                    QString::fromUtf8(
                        exception.what()
                    );

            append_log_(
                QString{
                    "Simulation start rejected: %1"
                }.arg(message)
            );

            QMessageBox::warning(
                this,
                "Potential validation failed",
                message
            );

            return;
        }
    }

    const std::size_t total_steps =
            static_cast<std::size_t>(
                request.total_time / request.dt
            );

    const std::size_t total_updates =
            request.n_particles * total_steps;

    cancellation_source_ =
            std::make_shared<std::stop_source>();

    simulation_completed_ = false;
    trajectory_dt_ = request.dt;

    if (request.interactive_mode) {
        trajectory_plot_->clear_points();
        burn_in_info_label_->setText(
            "Burn-in: available after simulation completes/upon accumulating 40 points"
        );

        trend_info_label_->setText(
            "Trend: available after simulation completes"
        );

        select_trend_button_->setText(
            "Select trend start"
        );
    } else {
        trajectory_plot_->clear_points();

        burn_in_info_label_->setText(
            "Burn-in: unavailable in Fast mode"
        );

        trend_info_label_->setText(
            "Trend: unavailable in Fast mode"
        );

        select_trend_button_->setText(
            "Select trend start"
        );
    }

    update_plot_tools_();

    update_show_graph_button_();

    if (request.interactive_mode) {
        show_trajectory_window_();
    } else {
        trajectory_dialog_->hide();
    }

    simulation_thread_ = new QThread{this};

    simulation_worker_ = new SimulationWorker{
        request,
        cancellation_source_
    };

    connect(
        simulation_worker_,
        &SimulationWorker::statistics_ready,
        this,
        [this](
    const QJsonObject &statistics
) {
            log_experiment_event_(
                "simulation_statistics",
                statistics
            );

            // Не подменяем отсутствующую CV-оценку
            // обычной скоростью.
            velocity_value_label_->setText(
                QStringLiteral("--")
            );

            if (
                statistics
                .value("control_variate_available")
                .toBool()
            ) {
                const QJsonValue velocity_json =
                        statistics.value(
                            "control_variate_velocity"
                        );

                const QJsonValue error_json =
                        statistics.value(
                            "control_variate_standard_error"
                        );

                if (
                    velocity_json.isDouble() &&
                    error_json.isDouble()
                ) {
                    const double velocity =
                            velocity_json.toDouble();

                    const double standard_error =
                            error_json.toDouble();

                    if (
                        std::isfinite(velocity) &&
                        std::isfinite(standard_error) &&
                        standard_error >= 0.0
                    ) {
                        velocity_value_label_->setText(
                            format_velocity_with_se(
                                velocity,
                                standard_error
                            )
                        );
                    }
                }
            }

            if (
                !statistics
                .value("available")
                .toBool()
            ) {
                append_log_(
                    "Velocity statistics unavailable: "
                    "the run may be incomplete or "
                    "contain fewer than two particles."
                );

                return;
            }

            const double velocity =
                    statistics
                    .value("mean_velocity")
                    .toDouble();

            const double standard_error =
                    statistics
                    .value("velocity_standard_error")
                    .toDouble();

            const double lower =
                    statistics
                    .value("velocity_ci95_lower")
                    .toDouble();

            const double upper =
                    statistics
                    .value("velocity_ci95_upper")
                    .toDouble();

            const bool contains_zero =
                    statistics
                    .value("ci95_contains_zero")
                    .toBool();

            append_log_(
                QString(
                    "Velocity statistics: "
                    "v = %1; SE = %2; "
                    "approx. 95% CI = [%3, %4]; "
                    "zero in CI = %5"
                )
                .arg(velocity, 0, 'e', 8)
                .arg(standard_error, 0, 'e', 8)
                .arg(lower, 0, 'e', 8)
                .arg(upper, 0, 'e', 8)
                .arg(
                    contains_zero
                        ? QStringLiteral("yes")
                        : QStringLiteral("no")
                )
            );

            append_log_(
                QString(
                    "Displacement statistics: "
                    "measurement time = %1; "
                    "mean = %2; "
                    "sample variance = %3; "
                    "mean square = %4"
                )
                .arg(
                    statistics
                    .value("measurement_time")
                    .toDouble(),
                    0, 'g', 10
                )
                .arg(
                    statistics
                    .value("mean_displacement")
                    .toDouble(),
                    0, 'e', 8
                )
                .arg(
                    statistics
                    .value("displacement_variance")
                    .toDouble(),
                    0, 'e', 8
                )
                .arg(
                    statistics
                    .value("mean_squared_displacement")
                    .toDouble(),
                    0, 'e', 8
                )
            );

            if (
                statistics
                .value("control_variate_available")
                .toBool()
            ) {
                const double cv_velocity =
                        statistics
                        .value("control_variate_velocity")
                        .toDouble();

                const double cv_error =
                        statistics
                        .value(
                            "control_variate_standard_error"
                        )
                        .toDouble();

                const double cv_lower =
                        statistics
                        .value("control_variate_ci95_lower")
                        .toDouble();

                const double cv_upper =
                        statistics
                        .value("control_variate_ci95_upper")
                        .toDouble();

                const bool cv_contains_zero =
                        statistics
                        .value(
                            "control_variate_ci95_contains_zero"
                        )
                        .toBool();

                append_log_(
                    QString(
                        "Control-variate velocity: "
                        "v = %1; SE = %2; "
                        "approx. 95% CI = [%3, %4]; "
                        "zero in CI = %5"
                    )
                    .arg(cv_velocity, 0, 'e', 8)
                    .arg(cv_error, 0, 'e', 8)
                    .arg(cv_lower, 0, 'e', 8)
                    .arg(cv_upper, 0, 'e', 8)
                    .arg(
                        cv_contains_zero
                            ? QStringLiteral("yes")
                            : QStringLiteral("no")
                    )
                );

                append_log_(
                    QString(
                        "Thermal sample contribution "
                        "to raw velocity: %1"
                    ).arg(
                        statistics
                        .value("mean_thermal_velocity")
                        .toDouble(),
                        0,
                        'e',
                        8
                    )
                );
            }
        },
        Qt::QueuedConnection
    );

    connect(
        simulation_worker_,
        &SimulationWorker::profile_prepared,
        this,
        [this](
    const QString &backend,
    qulonglong intervals,
    double preparation_seconds
) {
            append_log_(
                QString(
                    "Force backend: %1; "
                    "lookup intervals: %2; "
                    "profile preparation: %3 s"
                )
                .arg(backend)
                .arg(intervals)
                .arg(
                    preparation_seconds,
                    0,
                    'f',
                    6
                )
            );

            log_experiment_event_(
                "potential_backend_prepared",
                QJsonObject{
                    {
                        "backend",
                        backend
                    },
                    {
                        "lookup_intervals",
                        static_cast<qint64>(
                            intervals
                        )
                    },
                    {
                        "preparation_seconds",
                        preparation_seconds
                    }
                }
            );
        },
        Qt::QueuedConnection
    );

    simulation_worker_->moveToThread(
        simulation_thread_
    );

    connect(
        simulation_thread_,
        &QThread::started,
        simulation_worker_,
        &SimulationWorker::run
    );

    connect(
        simulation_worker_,
        &SimulationWorker::progress_updated,
        this,
        [this](
    qulonglong completed_steps,
    qulonglong total_steps_value,
    double time,
    double mean_x,
    double mean_velocity
) {
            if (total_steps_value == 0) {
                return;
            }

            const double fraction =
                    static_cast<double>(completed_steps) /
                    static_cast<double>(total_steps_value);

            const int progress_percent =
                    static_cast<int>(
                        std::lround(100.0 * fraction)
                    );

            progress_bar_->setRange(0, 100);
            progress_bar_->setValue(
                std::clamp(progress_percent, 0, 100)
            );

            status_label_->setText(
                QString(
                    "Running: %1% | t = %2"
                )
                .arg(progress_percent)
                .arg(
                    time,
                    0,
                    'g',
                    6
                )
            );

            trajectory_plot_->append_point(
                time,
                mean_x
            );
        },
        Qt::QueuedConnection
    );

    connect(
        simulation_worker_,
        &SimulationWorker::completed,
        this,
        [this, request](
    double mean_velocity,
    double mean_x_final,
    double elapsed_seconds,
    double throughput,
    std::size_t workers
) {
            elapsed_timer_.stop();

            const QString elapsed_text =
                    format_elapsed_seconds(
                        elapsed_seconds
                    );

            elapsed_live_label_->setText(
                QStringLiteral("Elapsed: %1")
                .arg(elapsed_text)
            );

            elapsed_value_label_->setText(
                elapsed_text
            );

            progress_bar_->setRange(0, 100);
            progress_bar_->setValue(100);
            progress_bar_->setVisible(false);

            final_x_value_label_->setText(
                QString::number(
                    mean_x_final,
                    'e',
                    12
                )
            );

            throughput_value_label_->setText(
                QString{"%1 M updates/s"}
                .arg(throughput, 0, 'f', 3)
            );

            workers_value_label_->setText(request.use_cuda
                                              ? QStringLiteral("—")
                                              : QString::number(static_cast<qulonglong>(workers)));

            const bool was_cancelled =
                    cancellation_source_ &&
                    cancellation_source_->stop_requested();

            simulation_completed_ =
                    request.interactive_mode;

            status_label_->setText(
                was_cancelled
                    ? "Cancelled (partial result)"
                    : "Completed"
            );

            append_log_(
                QString(
                    "Completed: raw velocity = %1, "
                    "<x_final> = %2, "
                    "time = %3, "
                    "throughput = %4 M updates/s"
                )
                .arg(
                    mean_velocity,
                    0,
                    'e',
                    12
                )
                .arg(
                    mean_x_final,
                    0,
                    'e',
                    12
                )
                .arg(
                    elapsed_text
                )
                .arg(
                    throughput,
                    0,
                    'f',
                    3
                )
            );

            {
                auto event_data = QJsonObject{
                    {
                        "mode",
                        request.interactive_mode
                            ? "interactive"
                            : "fast"
                    },
                    {
                        "status",
                        was_cancelled
                            ? "cancelled_partial_result"
                            : "completed"
                    },
                    {
                        "mean_velocity",
                        mean_velocity
                    },
                    {
                        "mean_x_final",
                        mean_x_final
                    },
                    {
                        "elapsed_seconds",
                        elapsed_seconds
                    },
                    {
                        "throughput_million_updates_per_second",
                        throughput
                    },
                    {
                        "workers_used",
                        static_cast<qint64>(workers)
                    },
                    {
                        "particles",
                        static_cast<qint64>(request.n_particles)
                    },
                    {
                        "dt",
                        request.dt
                    },
                    {
                        "total_time_requested",
                        request.total_time
                    },
                    {
                        "burn_in_steps",
                        static_cast<qint64>(
                            request.burn_in_steps
                        )
                    },
                    {
                        "trajectory_points",
                        request.interactive_mode
                            ? static_cast<qint64>(
                                trajectory_plot_->point_count()
                            )
                            : QJsonValue{0}
                    }
                };
                event_data.insert("compute_backend", request.use_cuda ? QStringLiteral("cuda") : QStringLiteral("cpu"));
                if (request.use_cuda) {
                    event_data.remove("workers_used");
                    event_data.insert("cuda_precision",
                                      request.cuda_double ? QStringLiteral("fp64") : QStringLiteral("mixed_fp32_fp64"));
                    event_data.insert("cuda_block_size", 256);
                }
                log_experiment_event_(
                    was_cancelled
                        ? "simulation_cancelled"
                        : "simulation_completed",
                    event_data);
            }

            if (request.interactive_mode) {
                trend_info_label_->setText(
                    was_cancelled
                        ? "Trend: partial trajectory, "
                        "select a start point"
                        : "Trend: select a start point"
                );
            } else {
                trend_info_label_->setText(
                    "Trend: unavailable in Fast mode"
                );
            }

            update_plot_tools_();

            update_show_graph_button_();
        }
    );

    connect(
        simulation_worker_,
        &SimulationWorker::failed,
        this,
        [this, request](const QString &message) {
            elapsed_timer_.stop();

            progress_bar_->setRange(0, 100);
            progress_bar_->setValue(0);
            progress_bar_->setVisible(false);

            elapsed_live_label_->setText("Elapsed: —");
            status_label_->setText("Failed");

            velocity_value_label_->setText(
                QStringLiteral("--")
            );

            append_log_(
                QString{"Simulation failed: %1"}
                .arg(message)
            );

            {
                auto event_data = QJsonObject{
                    {
                        "mode",
                        request.interactive_mode
                            ? "interactive"
                            : "fast"
                    },
                    {
                        "error",
                        message
                    },
                    {
                        "particles",
                        static_cast<qint64>(request.n_particles)
                    },
                    {
                        "dt",
                        request.dt
                    },
                    {
                        "total_time",
                        request.total_time
                    },
                    {
                        "burn_in_steps",
                        static_cast<qint64>(
                            request.burn_in_steps
                        )
                    },
                    {
                        "seed",
                        static_cast<qint64>(request.seed)
                    }
                };
                event_data.insert("compute_backend", request.use_cuda ? QStringLiteral("cuda") : QStringLiteral("cpu"));
                if (request.use_cuda) {
                    event_data.insert("cuda_precision",
                                      request.cuda_double ? QStringLiteral("fp64") : QStringLiteral("mixed_fp32_fp64"));
                }
                log_experiment_event_(
                    "simulation_failed",
                    event_data);
            }

            simulation_completed_ = false;

            trajectory_plot_->clear_trend();

            trend_info_label_->setText(
                "Trend: unavailable because "
                "the simulation failed"
            );

            update_plot_tools_();

            update_show_graph_button_();
        }
    );

    connect(
        simulation_worker_,
        &SimulationWorker::finished,
        simulation_thread_,
        &QThread::quit
    );

    connect(
        simulation_worker_,
        &SimulationWorker::finished,
        simulation_worker_,
        &QObject::deleteLater
    );

    connect(
        simulation_thread_,
        &QThread::finished,
        this,
        [this] {
            elapsed_timer_.stop();

            progress_bar_->setRange(0, 100);
            progress_bar_->setValue(0);
            progress_bar_->setVisible(false);

            if (elapsed_clock_.isValid()) {
                elapsed_clock_.invalidate();
            }

            simulation_thread_->deleteLater();

            simulation_thread_ = nullptr;
            simulation_worker_ = nullptr;
            cancellation_source_.reset();

            set_running_state_(false);
        }
    );

    velocity_value_label_->setText("Running...");
    final_x_value_label_->setText("Running...");
    elapsed_value_label_->setText("Running...");
    throughput_value_label_->setText("Running...");
    workers_value_label_->setText(request.use_cuda ? QStringLiteral("—") : QStringLiteral("Running..."));

    status_label_->setText(
        request.interactive_mode
            ? "Starting interactive solver..."
            : "Starting optimized fast solver..."
    );

    append_log_(
        QString{
            "Run started: mode = %1, particles = %2, "
            "T = %3, dt = %4, seed = %5%6"
        }
        .arg(
            request.interactive_mode
                ? "interactive"
                : "fast"
        )
        .arg(
            static_cast<qulonglong>(
                request.n_particles
            )
        )
        .arg(request.total_time, 0, 'g', 12)
        .arg(request.dt, 0, 'g', 12)
        .arg(request.seed)
        .arg(request.use_cuda
                 ? QStringLiteral(", backend = CUDA, precision = %1").arg(
                     request.cuda_double ? QStringLiteral("fp64") : QStringLiteral("mixed_fp32_fp64"))
                 : QStringLiteral(", backend = CPU, workers = %1").arg(
                     request.requested_workers == 0
                         ? QStringLiteral("auto")
                         : QString::number(static_cast<qulonglong>(request.requested_workers))))
    );

    append_log_(
        QString{
            "Work estimate: %1 physical steps, "
            "%2 particle updates."
        }
        .arg(
            static_cast<qulonglong>(
                total_steps
            )
        )
        .arg(
            static_cast<qulonglong>(
                total_updates
            )
        )
    );


    const QJsonObject modulation_log =
            ModulationPanel::settings_json(
                request.modulation
            );

    append_log_(
        QString(
            "Modulation settings: %1"
        ).arg(
            QString::fromUtf8(
                QJsonDocument(
                    modulation_log
                ).toJson(
                    QJsonDocument::Compact
                )
            )
        )
    );

    {
        auto event_data = QJsonObject{
            {
                "mode",
                request.interactive_mode
                    ? "interactive"
                    : "fast"
            },
            {
                "modulation",
                modulation_log
            },
            {
                "v1",
                request.v1
            },
            {
                "v2",
                request.v2
            },
            {
                "dt",
                request.dt
            },
            {
                "total_time",
                request.total_time
            },
            {
                "x0",
                request.x0
            },
            {"dynamics", dynamics_to_json(request.dynamics)},
            {
                "initial_position_distribution",
                initial_position_to_json(request.initial_positions, request.x0)
            },
            {
                "total_steps",
                static_cast<qint64>(total_steps)
            },
            {
                "particles",
                static_cast<qint64>(request.n_particles)
            },
            {
                "burn_in_steps",
                static_cast<qint64>(
                    request.burn_in_steps
                )
            },
            {
                "seed",
                static_cast<qint64>(request.seed)
            },
            {
                "requested_workers",
                request.requested_workers == 0
                    ? QJsonValue{"auto"}
                    : QJsonValue{
                        static_cast<qint64>(
                            request.requested_workers
                        )
                    }
            },
            {
                "batch_steps",
                static_cast<qint64>(request.batch_steps)
            },
            {
                "cancellation_check_steps",
                static_cast<qint64>(
                    request.cancellation_check_steps
                )
            },
            {
                "use_lookup_table",
                request.use_lookup_table
            },
            {
                "lookup_intervals",
                static_cast<qint64>(
                    request.use_lookup_table
                        ? request.lookup_intervals
                        : 0
                )
            }
        };
        event_data.insert("compute_backend", request.use_cuda ? QStringLiteral("cuda") : QStringLiteral("cpu"));
        if (request.use_cuda) {
            event_data.remove("requested_workers");
            event_data.insert("cuda_precision",
                              request.cuda_double ? QStringLiteral("fp64") : QStringLiteral("mixed_fp32_fp64"));
        }
        log_experiment_event_(
            "simulation_started",
            event_data);
    }

    set_running_state_(true);

    if (request.interactive_mode) {
        progress_bar_->setRange(0, 100);
        progress_bar_->setValue(0);
        progress_bar_->setTextVisible(true);
        progress_bar_->setFormat("%p %");
    } else {
        progress_bar_->setRange(0, 0);
        progress_bar_->setTextVisible(false);
    }

    progress_bar_->setVisible(true);

    elapsed_live_label_->setText("Elapsed: 0.000 s");
    elapsed_clock_.start();
    elapsed_timer_.start();

    simulation_thread_->start();
}

void MainWindow::cancel_simulation_() {
    if (!cancellation_source_) {
        return;
    }

    cancellation_source_->request_stop();

    cancel_button_->setEnabled(false);

    status_label_->setText(
        "Cancellation requested..."
    );

    append_log_(
        "Cancellation requested. "
        "The solver stops at its next cancellation check."
    );

    log_experiment_event_(
        "cancellation_requested",
        QJsonObject{
            {
                "mode",
                mode_combo_->currentData().toBool()
                    ? "interactive"
                    : "fast"
            },
            {
                "elapsed_seconds",
                elapsed_clock_.isValid()
                    ? static_cast<double>(
                          elapsed_clock_.elapsed()
                      ) / 1000.0
                    : 0.0
            }
        }
    );
}

void MainWindow::show_potential_window_() {
    if (
        simulation_thread_ ||
        potential_state_ != PotentialState::Ready ||
        !active_potential_definition_
    ) {
        return;
    }

    const PotentialDefinition &definition =
            *active_potential_definition_;

    if (!definition.profile.periodic) {
        QMessageBox::information(
            this,
            "Potential preview",
            "This potential is non-periodic. "
            "A one-period preview is not available."
        );

        return;
    }

    try {
        PotentialPreviewDialog dialog{
            definition,
            potential_values_from_controls_(),
            this
        };

        dialog.exec();
    } catch (const std::exception &exception) {
        const QString message = QString::fromUtf8(
            exception.what()
        );

        append_log_(
            QString{
                "Potential preview failed: %1"
            }.arg(message)
        );

        QMessageBox::warning(
            this,
            "Potential preview",
            message
        );
    }
}

void MainWindow::show_trajectory_window_() {
    if (!trajectory_dialog_) {
        return;
    }

    trajectory_dialog_->show();
    trajectory_dialog_->raise();
    trajectory_dialog_->activateWindow();

    update_show_graph_button_();
}

void MainWindow::begin_trend_selection_() {
    if (
        !simulation_completed_ ||
        !trajectory_plot_
    ) {
        return;
    }

    trajectory_plot_->begin_trend_selection();
}

void MainWindow::clear_trend_() {
    if (!trajectory_plot_) {
        return;
    }

    trajectory_plot_->clear_trend();
}

void MainWindow::validate_burn_in_() {
    if (
        !simulation_completed_ ||
        !trajectory_plot_ ||
        trajectory_dt_ <= 0.0
    ) {
        return;
    }

    trajectory_plot_->validate_burn_in(
        trajectory_dt_,
        burn_in_tolerance_spin_->value() / 100.0
    );
}

void MainWindow::clear_burn_in_validation_() {
    if (!trajectory_plot_) {
        return;
    }

    trajectory_plot_->clear_burn_in_validation();
}

void MainWindow::export_trajectory_() {
    if (
        !trajectory_plot_ ||
        trajectory_plot_->point_count() == 0
    ) {
        return;
    }

    const QString csv_filter =
            "CSV data (*.csv)";

    const QString png_filter =
            "PNG image (*.png)";

    const QString jpg_filter =
            "JPEG image (*.jpg *.jpeg)";

    QString selected_filter = csv_filter;

    QString file_name = QFileDialog::getSaveFileName(
        trajectory_dialog_,
        "Export trajectory",
        QDir::homePath() +
        "/mean_position_trajectory.csv",
        csv_filter +
        ";;" +
        png_filter +
        ";;" +
        jpg_filter,
        &selected_filter
    );

    if (file_name.isEmpty()) {
        return;
    }

    if (selected_filter == csv_filter) {
        if (!file_name.endsWith(
            ".csv",
            Qt::CaseInsensitive
        )) {
            file_name += ".csv";
        }

        export_trajectory_csv_(file_name);
        return;
    }

    if (selected_filter == png_filter) {
        if (!file_name.endsWith(
            ".png",
            Qt::CaseInsensitive
        )) {
            file_name += ".png";
        }

        export_plot_image_(
            file_name,
            "PNG"
        );

        return;
    }

    if (
        !file_name.endsWith(
            ".jpg",
            Qt::CaseInsensitive
        ) &&
        !file_name.endsWith(
            ".jpeg",
            Qt::CaseInsensitive
        )
    ) {
        file_name += ".jpg";
    }

    export_plot_image_(
        file_name,
        "JPG"
    );
}

void MainWindow::export_trajectory_csv_(
    const QString &file_name
) {
    QSaveFile file{file_name};

    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(
            trajectory_dialog_,
            "Export CSV",
            QString{
                "Cannot write file:\n%1"
            }.arg(file.errorString())
        );

        return;
    }

    file.write("\xEF\xBB\xBF", 3);

    QTextStream stream{&file};

    stream.setEncoding(
        QStringConverter::Utf8
    );

    stream.setRealNumberNotation(
        QTextStream::ScientificNotation
    );

    stream.setRealNumberPrecision(12);

    const std::vector<QPointF> points =
            trajectory_plot_->points();

    const TrajectoryPlotWidget::LinearTrend trend =
            trajectory_plot_->trend();

    stream << "time;mean_x;trend_x;is_trend_region\n";

    for (
        std::size_t index = 0;
        index < points.size();
        ++index
    ) {
        const QPointF &point = points[index];

        stream << point.x() << ';'
                << point.y() << ';';

        if (
            trend.valid &&
            index >= trend.start_index
        ) {
            const double trend_x =
                    trend.intercept +
                    trend.slope * point.x();

            stream << trend_x << ";1\n";
        } else {
            stream << ";0\n";
        }
    }

    if (!file.commit()) {
        QMessageBox::warning(
            trajectory_dialog_,
            "Export CSV",
            QString{
                "Cannot save file:\n%1"
            }.arg(file.errorString())
        );

        return;
    }

    QMessageBox::information(
        trajectory_dialog_,
        "Export CSV",
        QString{
            "Trajectory exported to:\n%1"
        }.arg(
            QDir::toNativeSeparators(
                file_name
            )
        )
    );

    log_experiment_event_(
        "trajectory_exported",
        QJsonObject{
            {
                "format",
                "csv"
            },
            {
                "file_path",
                QFileInfo{file_name}.absoluteFilePath()
            },
            {
                "trajectory_points",
                static_cast<qint64>(
                    trajectory_plot_->point_count()
                )
            },
            {
                "has_trend",
                trajectory_plot_->has_trend()
            },
            {
                "has_burn_in_validation",
                trajectory_plot_->has_burn_in_validation()
            }
        }
    );
}

void MainWindow::export_plot_image_(
    const QString &file_name,
    const QString &format
) {
    const QPixmap plot_image =
            trajectory_plot_->grab();

    const int quality =
            format == "JPG"
                ? 95
                : -1;

    if (!plot_image.save(
        file_name,
        format.toUtf8().constData(),
        quality
    )) {
        QMessageBox::warning(
            trajectory_dialog_,
            QString{"Export %1"}.arg(format),
            QString{
                "Cannot save image:\n%1"
            }.arg(
                QDir::toNativeSeparators(
                    file_name
                )
            )
        );

        return;
    }

    QMessageBox::information(
        trajectory_dialog_,
        QString{"Export %1"}.arg(format),
        QString{
            "Graph exported to:\n%1"
        }.arg(
            QDir::toNativeSeparators(
                file_name
            )
        )
    );

    log_experiment_event_(
        "plot_exported",
        QJsonObject{
            {
                "format",
                format.toLower()
            },
            {
                "file_path",
                QFileInfo{file_name}.absoluteFilePath()
            },
            {
                "trajectory_points",
                static_cast<qint64>(
                    trajectory_plot_->point_count()
                )
            },
            {
                "has_trend",
                trajectory_plot_->has_trend()
            },
            {
                "has_burn_in_validation",
                trajectory_plot_->has_burn_in_validation()
            }
        }
    );
}

void MainWindow::update_plot_tools_() {
    if (
        !trajectory_plot_ ||
        !select_trend_button_ ||
        !clear_trend_button_ ||
        !highlight_trend_range_check_ ||
        !validate_burn_in_button_ ||
        !burn_in_tolerance_spin_ ||
        !clear_burn_in_button_ ||
        !export_button_
    ) {
        return;
    }

    const bool trend_is_available =
            simulation_completed_ &&
            trajectory_plot_->point_count() >= 3;

    const bool export_is_available =
            simulation_completed_ &&
            trajectory_plot_->point_count() > 0;

    const bool burn_in_validation_is_available =
            simulation_completed_ &&
            trajectory_plot_->point_count() >= 40;

    burn_in_tolerance_spin_->setEnabled(
        burn_in_validation_is_available
    );

    select_trend_button_->setEnabled(
        trend_is_available &&
        !trajectory_plot_->is_selecting_trend_start()
    );

    clear_trend_button_->setEnabled(
        trend_is_available &&
        (
            trajectory_plot_->has_trend() ||
            trajectory_plot_->is_selecting_trend_start()
        )
    );

    highlight_trend_range_check_->setEnabled(
        trajectory_plot_->has_trend()
    );

    export_button_->setEnabled(
        export_is_available
    );

    validate_burn_in_button_->setEnabled(
        burn_in_validation_is_available
    );

    clear_burn_in_button_->setEnabled(
        trajectory_plot_->has_burn_in_validation()
    );
}

void MainWindow::update_show_graph_button_() {
    const bool interactive_mode =
            mode_combo_->currentData().toBool();

    const bool graph_is_hidden =
            trajectory_dialog_ &&
            !trajectory_dialog_->isVisible();

    show_graph_button_->setEnabled(
        interactive_mode &&
        graph_is_hidden
    );
}

bool MainWindow::eventFilter(
    QObject *watched,
    QEvent *event
) {
    if (
        watched == simulation_group_ &&
        event->type() == QEvent::Resize &&
        status_label_
    ) {
        status_label_->setFixedWidth(
            simulation_group_->width()
        );
    }

    if (
        watched == trajectory_dialog_ &&
        (
            event->type() == QEvent::Show ||
            event->type() == QEvent::Hide
        )
    ) {
        QTimer::singleShot(
            0,
            this,
            [this] {
                update_show_graph_button_();
            }
        );
    }

    return QMainWindow::eventFilter(
        watched,
        event
    );
}

void MainWindow::set_running_state_(bool is_running) {
    cancel_button_->setEnabled(is_running);
    dynamics_panel_->setEnabled(!is_running);

    mode_combo_->setEnabled(!is_running);

    modulation_panel_->setEnabled(
        !is_running
    );

    dt_spin_->setEnabled(!is_running);
    total_time_spin_->setEnabled(!is_running);
    x0_spin_->setEnabled(!is_running);

    particles_spin_->setEnabled(!is_running);
    burn_in_spin_->setEnabled(!is_running);
    seed_spin_->setEnabled(!is_running);
    workers_spin_->setEnabled(!is_running);
    compute_device_combo_->setEnabled(!is_running);
    precision_combo_->setEnabled(!is_running);

    update_potential_controls_(
        is_running
    );
    update_show_graph_button_();
    update_plot_tools_();
}

void MainWindow::append_log_(
    const QString &message
) {
    log_output_->appendPlainText(message);
}

void MainWindow::rebuild_potential_fields_(
    const std::vector<
        PotentialParameterDefinition
    > &parameters
) {
    potential_parameter_spins_.clear();

    while (
        potential_parameters_form_->rowCount() > 0
    ) {
        potential_parameters_form_->
                removeRow(0);
    }

    for (const auto &parameter: parameters) {
        auto *spin = make_double_spin_box(
            parameter.minimum,
            parameter.maximum,
            parameter.default_value,
            parameter.decimals,
            parameter.step
        );

        spin->setToolTip(
            QString::fromStdString(
                parameter.description
            )
        );

        const QString label =
                QString::fromStdString(
                    parameter.label
                );

        const QString id =
                QString::fromStdString(
                    parameter.id
                );

        potential_parameters_form_->addRow(
            label + ":",
            spin
        );

        potential_parameter_spins_.insert(
            id,
            spin
        );
    }
}

PotentialParameterValues
MainWindow::potential_values_from_controls_() const {
    PotentialParameterValues values;

    for (
        auto iterator =
                potential_parameter_spins_.cbegin();

        iterator !=
        potential_parameter_spins_.cend();

        ++iterator
    ) {
        values.emplace(
            iterator.key().toStdString(),
            iterator.value()->value()
        );
    }

    return values;
}

void MainWindow::use_builtin_potential_() {
    if (
        simulation_thread_ ||
        potential_state_ ==
        PotentialState::Validating
    ) {
        return;
    }

    const std::vector<
        PotentialParameterDefinition
    > parameters{
        PotentialParameterDefinition{
            .id = "V1",
            .label = "V₁",
            .description =
            "Amplitude of the first harmonic.",
            .default_value = 0.20,
            .minimum = -100.0,
            .maximum = 100.0,
            .step = 0.01,
            .decimals = 8
        },

        PotentialParameterDefinition{
            .id = "V2",
            .label = "V₂",
            .description =
            "Amplitude of the second harmonic.",
            .default_value = 0.10,
            .minimum = -100.0,
            .maximum = 100.0,
            .step = 0.01,
            .decimals = 8
        }
    };

    rebuild_potential_fields_(
        parameters
    );

    active_potential_definition_.reset();

    potential_state_ =
            PotentialState::Ready;

    potential_info_label_->setText(
        "Built-in biharmonic profile\n"
        "Periodic; period = 1"
    );

    potential_drop_area_->set_message(
        "Built-in profile selected. "
        "Drop a potential file to replace it."
    );

    update_potential_controls_(
        false
    );

    append_log_(
        "Selected built-in biharmonic profile."
    );

    log_experiment_event_(
        "potential_builtin_selected"
    );
}

void MainWindow::update_potential_controls_(
    bool is_running
) {
    if (initial_position_panel_) {
        const bool ready = potential_state_ == PotentialState::Ready;
        const bool periodic = !active_potential_definition_ ||
                              active_potential_definition_->profile.periodic;
        const double period = active_potential_definition_
                                  ? active_potential_definition_->profile.period
                                  : 1.0;
        initial_position_panel_->set_period_available(ready && periodic, period);
        initial_position_panel_->setEnabled(!is_running && ready);
    }

    const bool validating =
            potential_state_ ==
            PotentialState::Validating;

    run_button_->setEnabled(
        !is_running &&
        potential_state_ ==
        PotentialState::Ready
    );

    open_potential_button_->setEnabled(
        !is_running &&
        !validating
    );

    builtin_potential_button_->setEnabled(
        !is_running &&
        !validating
    );

    show_potential_button_->setEnabled(
        !is_running &&
        potential_state_ == PotentialState::Ready &&
        active_potential_definition_.has_value()
    );

    potential_drop_area_->setEnabled(
        !is_running &&
        !validating
    );

    potential_parameters_scroll_->setEnabled(
        !is_running &&
        potential_state_ ==
        PotentialState::Ready
    );

    const bool lookup_available =
            potential_state_ == PotentialState::Ready &&
            active_potential_definition_.has_value() &&
            active_potential_definition_->profile.periodic;

    const bool gpu_selected = compute_device_combo_->currentData().toBool();
    const bool incompatible = gpu_selected && active_potential_definition_ && !active_potential_definition_->profile.
                              periodic;
    const QSignalBlocker blocker(lookup_table_check_);
    lookup_table_check_->setChecked(lookup_available && (gpu_selected || cpu_approximate_force_));
    lookup_table_check_->setEnabled(!is_running && lookup_available && !gpu_selected);
    lookup_table_check_->setToolTip(gpu_selected && lookup_available
                                        ? "Required on GPU for loaded periodic potentials."
                                        : "Use a precomputed spatial derivative table for a loaded periodic potential.");
    run_button_->setToolTip(incompatible ? "Select CPU for a non-periodic potential." : "");
    if (incompatible) run_button_->setEnabled(false);
}

void MainWindow::load_potential_file_(
    const QString &file_name
) {
    if (
        simulation_thread_ ||
        potential_state_ ==
        PotentialState::Validating
    ) {
        return;
    }

    potential_state_ =
            PotentialState::Validating;

    potential_drop_area_->set_message(
        "Validating potential..."
    );

    update_potential_controls_(
        false
    );

    QTimer::singleShot(
        0,
        this,
        [this, file_name] {
            const QFileInfo file_info{
                file_name
            };

            QString failure_reason;

            if (
                !file_name.endsWith(
                    ".bmpotential",
                    Qt::CaseInsensitive
                ) &&
                !file_name.endsWith(
                    ".json",
                    Qt::CaseInsensitive
                )
            ) {
                failure_reason =
                        "Expected a .bmpotential "
                        "or .json file.";
            } else if (
                file_info.exists() &&
                file_info.size() >
                1'048'576
            ) {
                failure_reason =
                        "Potential file exceeds "
                        "the 1 MiB limit.";
            }

            PotentialConfigParseResult result;

            if (failure_reason.isEmpty()) {
                result =
                        PotentialConfigParser::
                        parse_file(
                            file_name
                        );

                if (
                    !result.is_success()
                ) {
                    failure_reason =
                            result.error_message;
                }
            }

            if (
                !failure_reason.isEmpty()
            ) {
                potential_state_ =
                        PotentialState::Invalid;

                potential_drop_area_->set_message(
                    "Invalid potential. "
                    "Load another file or use built-in.",
                    failure_reason
                );

                potential_info_label_->setText(
                    "Potential validation failed.\n"
                    "Simulation is disabled."
                );

                append_log_(
                    QString{
                        "Potential rejected: %1\n%2"
                    }
                    .arg(
                        file_name,
                        failure_reason
                    )
                );

                log_experiment_event_(
                    "potential_rejected",
                    QJsonObject{
                        {
                            "file_path",
                            file_info
                            .absoluteFilePath()
                        },
                        {
                            "error",
                            failure_reason
                        }
                    }
                );

                update_potential_controls_(
                    false
                );

                return;
            }

            const PotentialDefinition &
                    definition =
                    *result.definition;

            rebuild_potential_fields_(
                definition.parameters
            );

            active_potential_definition_ =
                    std::move(
                        result.definition
                    );

            potential_state_ =
                    PotentialState::Ready;

            const auto &active =
                    *active_potential_definition_;

            potential_info_label_->setText(
                QString{
                    "%1\n%2"
                }
                .arg(
                    QString::fromStdString(
                        active.name
                    ),
                    active.profile.periodic
                        ? QString{
                            "Periodic; period = %1"
                        }.arg(
                            active.profile.period,
                            0,
                            'g',
                            12
                        )
                        : QString{
                            "Non-periodic"
                        }
                )
            );

            potential_drop_area_->set_message(
                QString{
                    "Loaded: %1"
                }.arg(
                    QString::fromStdString(
                        active.name
                    )
                ),
                file_info.absoluteFilePath()
            );

            append_log_(
                QString{
                    "Potential loaded: %1\n%2"
                }.arg(
                    QString::fromStdString(
                        active.name
                    ),
                    file_info.absoluteFilePath()
                )
            );

            QJsonArray warnings;

            for (
                const QString &warning:
                result.warnings
            ) {
                warnings.append(
                    warning
                );

                append_log_(
                    QString{
                        "Potential warning: %1"
                    }.arg(warning)
                );
            }

            log_experiment_event_(
                "potential_loaded",
                QJsonObject{
                    {
                        "id",
                        QString::fromStdString(
                            active.id
                        )
                    },
                    {
                        "name",
                        QString::fromStdString(
                            active.name
                        )
                    },
                    {
                        "file_path",
                        file_info
                        .absoluteFilePath()
                    },
                    {
                        "warnings",
                        warnings
                    }
                }
            );

            update_potential_controls_(
                false
            );
        }
    );
}

void MainWindow::log_experiment_event_(
    const QString &event_name,
    const QJsonObject &data
) {
    if (
        experiment_logger_.write_event(
            event_name,
            data
        )
    ) {
        return;
    }

    append_log_(
        QString{
            "Warning: unable to write experiment log: %1"
        }.arg(
            experiment_logger_.last_error()
        )
    );
}
