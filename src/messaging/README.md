Not built. `src/CMakeLists.txt` compiles the root-level sources, so edits here
do not reach the firmware. These files are an alternative split of the built
`mesh_manager`/`mesh_protocol`/`mesh_relay` code kept for a future refactor;
change the built code first and port the change here.
