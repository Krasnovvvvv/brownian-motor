cmake_minimum_required(VERSION 3.28)

project(brownian-motor)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

set(
    app_icon_resource_windows
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/brownian-motor.rc"
)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

find_path(
        EXPRTK_INCLUDE_DIR
        NAMES exprtk.hpp
        REQUIRED
)

add_executable(brownian-motor
        main.cpp

        include/core/BurnInValidator.h
        src/core/BurnInValidator.cpp

        include/gui/MainWindow.h
        src/gui/MainWindow.cpp

        include/gui/SimulationWorker.h
        src/gui/SimulationWorker.cpp

        include/gui/CompactDoubleSpinBox.h

        include/gui/TrajectoryPlotWidget.h
        src/gui/TrajectoryPlotWidget.cpp

        include/core/ExperimentLogger.h
        src/core/ExperimentLogger.cpp

        include/core/PotentialDefinition.h

        include/core/ExpressionEvaluator.h
        src/core/ExpressionEvaluator.cpp

        include/core/PotentialConfigParser.h
        src/core/PotentialConfigParser.cpp

        include/gui/PotentialDropArea.h
        src/gui/PotentialDropArea.cpp

        include/core/PotentialDerivativeCheck.h
        src/core/PotentialDerivativeCheck.cpp

        include/profiles/TabulatedPeriodicProfile.h

        include/gui/ModulationPanel.h
        src/gui/ModulationPanel.cpp

        include/modulations/RectangularModulation.h

        include/gui/PotentialPreviewDialog.h
        src/gui/PotentialPreviewDialog.cpp

        resources/icons.qrc
        ${app_icon_resource_windows}
)

if (MINGW)
    set_source_files_properties(
            src/core/ExpressionEvaluator.cpp
            PROPERTIES
            COMPILE_OPTIONS "-Wa,-mbig-obj"
    )
endif()

option(BM_ENABLE_CUDA "Build the CUDA simulation backend" OFF)
if(BM_ENABLE_CUDA)
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    add_library(bm-cuda STATIC src/solver/CudaBackend.cu)
    set_target_properties(bm-cuda PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    target_include_directories(bm-cuda PRIVATE include)
    target_link_libraries(bm-cuda PUBLIC CUDA::cudart PRIVATE CUDA::curand)
    target_link_libraries(brownian-motor PRIVATE bm-cuda)
    target_compile_definitions(brownian-motor PRIVATE BM_CUDA=1)
endif()

if (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set_property(SOURCE src/core/ExpressionEvaluator.cpp
            APPEND PROPERTY COMPILE_OPTIONS /bigobj)
endif()

target_include_directories(brownian-motor PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${EXPRTK_INCLUDE_DIR}
)

target_link_libraries(brownian-motor PRIVATE
        Qt6::Widgets
)

if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(brownian-motor PRIVATE
            $<$<CONFIG:Release>:-O3>
            $<$<CONFIG:Release>:-march=native>
    )
endif()

include(CTest)

if (BUILD_TESTING)
    add_executable(
            exprtk-smoke-test
            tests/ExprTkSmokeTest.cpp

            include/core/PotentialDefinition.h

            include/core/ExpressionEvaluator.h
            src/core/ExpressionEvaluator.cpp

            include/core/PotentialDerivativeCheck.h
            src/core/PotentialDerivativeCheck.cpp
    )

    target_include_directories(
            exprtk-smoke-test
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    add_test(
            NAME exprtk-smoke-test
            COMMAND exprtk-smoke-test
    )

    add_executable(
            potential-config-parser-smoke-test
            tests/PotentialConfigParserSmokeTest.cpp

            include/core/PotentialDefinition.h

            include/core/ExpressionEvaluator.h
            src/core/ExpressionEvaluator.cpp

            include/core/PotentialConfigParser.h
            src/core/PotentialConfigParser.cpp

            include/core/PotentialDerivativeCheck.h
            src/core/PotentialDerivativeCheck.cpp
    )

    target_include_directories(
            potential-config-parser-smoke-test
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    target_link_libraries(
            potential-config-parser-smoke-test
            PRIVATE
            Qt6::Core
    )

    target_compile_definitions(
            potential-config-parser-smoke-test
            PRIVATE
            "BROWNIAN_MOTOR_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\""
    )

    add_test(
            NAME potential-config-parser-smoke-test
            COMMAND potential-config-parser-smoke-test
    )

    add_executable(
            potential-equivalence-test

            tests/PotentialEquivalenceTest.cpp

            include/core/PotentialDefinition.h

            include/core/ExpressionEvaluator.h
            src/core/ExpressionEvaluator.cpp

            include/core/PotentialDerivativeCheck.h
            src/core/PotentialDerivativeCheck.cpp

            include/core/PotentialConfigParser.h
            src/core/PotentialConfigParser.cpp
    )

    target_include_directories(
            potential-equivalence-test
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    target_link_libraries(
            potential-equivalence-test
            PRIVATE
            Qt6::Core
    )

    target_compile_definitions(
            potential-equivalence-test
            PRIVATE
            "BROWNIAN_MOTOR_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\""
    )

    add_test(
            NAME potential-equivalence-test
            COMMAND potential-equivalence-test
    )

    add_executable(
            potential-performance-benchmark

            tests/PotentialPerformanceBenchmark.cpp

            src/core/ExpressionEvaluator.cpp
            src/core/PotentialDerivativeCheck.cpp
            src/core/PotentialConfigParser.cpp
    )

    target_include_directories(
            potential-performance-benchmark
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    target_link_libraries(
            potential-performance-benchmark
            PRIVATE
            Qt6::Core
    )

    target_compile_definitions(
            potential-performance-benchmark
            PRIVATE
            "BROWNIAN_MOTOR_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\""
    )

    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(
                potential-performance-benchmark
                PRIVATE
                $<$<CONFIG:Release>:-O3>
                $<$<CONFIG:Release>:-march=native>
        )
    endif()

    add_executable(
            potential-lookup-benchmark
            tests/PotentialLookupBenchmark.cpp
            src/core/ExpressionEvaluator.cpp
            src/core/PotentialDerivativeCheck.cpp
            src/core/PotentialConfigParser.cpp
    )

    target_include_directories(
            potential-lookup-benchmark
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    target_link_libraries(
            potential-lookup-benchmark
            PRIVATE
            Qt6::Core
    )

    target_compile_definitions(
            potential-lookup-benchmark
            PRIVATE
            "BROWNIAN_MOTOR_SOURCE_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\""
    )

    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(
                potential-lookup-benchmark
                PRIVATE
                $<$<CONFIG:Release>:-O3>
                $<$<CONFIG:Release>:-march=native>
        )
    endif()

    add_executable(
            piecewise-integration-smoke-test

            tests/piecewise_integration_smoke.cpp

            include/core/PotentialDefinition.h

            include/core/ExpressionEvaluator.h
            src/core/ExpressionEvaluator.cpp

            include/core/PotentialConfigParser.h
            src/core/PotentialConfigParser.cpp

            include/core/PotentialDerivativeCheck.h
            src/core/PotentialDerivativeCheck.cpp

            include/profiles/TabulatedPeriodicProfile.h
    )

    target_include_directories(
            piecewise-integration-smoke-test
            PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
            ${EXPRTK_INCLUDE_DIR}
    )

    target_link_libraries(
            piecewise-integration-smoke-test
            PRIVATE
            Qt6::Core
    )

    add_test(
            NAME piecewise-integration-smoke-test
            COMMAND
            piecewise-integration-smoke-test
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/potentials/piecewise_linear_ratchet.bmpotential"
    )

endif()
# Initial-coordinate distributions: existing targets remain unchanged.
target_sources(brownian-motor PRIVATE
    include/core/InitialPositionDistribution.h
    include/core/InitialPositionJson.h
    include/gui/InitialPositionPanel.h
    src/gui/InitialPositionPanel.cpp
)

if (BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(initial-position-smoke-test
        tests/InitialPositionSmokeTest.cpp
    )
    set_target_properties(initial-position-smoke-test PROPERTIES
        AUTOMOC OFF
        AUTOUIC OFF
        AUTORCC OFF
    )
    target_include_directories(initial-position-smoke-test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(initial-position-smoke-test PRIVATE Threads::Threads)
    add_test(NAME initial-position-smoke-test COMMAND initial-position-smoke-test)
endif()

# Inertial dynamics: existing application and test targets remain unchanged.
target_sources(brownian-motor PRIVATE
    include/core/DynamicsSettings.h
    include/core/DynamicsJson.h
    include/solver/ExponentialInertialStep.h
    include/gui/DynamicsPanel.h
    src/gui/DynamicsPanel.cpp
)

# Headless Brownian Motor CLI
option(BM_BUILD_CLI "Build the fast console frontend" ON)
if(BM_BUILD_CLI)
    find_package(Threads REQUIRED)
    add_executable(brownian-motor-cli
        src/cli/BrownianMotorCli.cpp
        include/gui/SimulationWorker.h
        src/gui/SimulationWorker.cpp
        src/core/ExpressionEvaluator.cpp
        src/core/PotentialConfigParser.cpp
        src/core/PotentialDerivativeCheck.cpp
    )
    set_target_properties(brownian-motor-cli PROPERTIES
        WIN32_EXECUTABLE OFF AUTOMOC ON AUTOUIC OFF AUTORCC OFF)
    target_include_directories(brownian-motor-cli PRIVATE include "${EXPRTK_INCLUDE_DIR}")
    target_link_libraries(brownian-motor-cli PRIVATE Qt6::Core Threads::Threads)
    if(BM_ENABLE_CUDA)
        target_link_libraries(brownian-motor-cli PRIVATE bm-cuda)
        target_compile_definitions(brownian-motor-cli PRIVATE BM_CUDA=1)
    endif()
    if(MSVC)
        set_property(SOURCE src/cli/BrownianMotorCli.cpp APPEND PROPERTY COMPILE_OPTIONS /utf-8)
    endif()
endif()
