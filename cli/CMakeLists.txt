add_executable(flowget-cli
               src/main.cpp
               src/get_args.cpp
               src/common_args.cpp
               src/probe_args.cpp
               src/help_text.cpp
               src/exit_code.cpp
               src/console_cancel.cpp)
add_executable(FlowGet::cli ALIAS flowget-cli)

target_link_libraries(flowget-cli PRIVATE FlowGet::core)

flowget_set_warnings(flowget-cli)
