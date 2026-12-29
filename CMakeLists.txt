option(DPGR_BUILD_LEGACY "Build historical DPGR phase executables" OFF)

if(DPGR_BUILD_LEGACY)
build_exec(
  EXECNAME dpgr
  SOURCE_FILES legacy/mobility_cluster/dpgr.cc legacy/mobility_cluster/mobility.cc legacy/mobility_cluster/decision.cc
  LIBRARIES_TO_LINK ${libcore}
  EXECUTABLE_DIRECTORY_PATH ${CMAKE_OUTPUT_DIRECTORY}/scratch/DPGR
)

add_subdirectory(archive/p5)
add_subdirectory(archive/p6)
endif()

build_exec(
  EXECNAME role_integrated_phase_a
  SOURCE_FILES src/engine.cc
  HEADER_FILES src/model.h src/decision_policy.h src/u2_candidate_policy.h src/transaction_guard.h src/trace_loader.h src/metrics.h src/scheduler_v2.h src/components/engine_core.inc src/components/control_transport.inc src/components/mobility_intent.inc src/components/control_cache.inc src/components/membership_transaction.inc src/components/control_dispatch.inc src/components/data_plane.inc src/components/metrics_output.inc
  LIBRARIES_TO_LINK ${libcore} ${libnetwork} ${libinternet} ${libwifi} ${libmobility}
  EXECUTABLE_DIRECTORY_PATH ${CMAKE_OUTPUT_DIRECTORY}/scratch/DPGR/p6
)
