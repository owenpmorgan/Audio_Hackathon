# Package (or re-package) a user IP core in ip_repo/<name> from its HDL.
# extra tclargs: <core_dir> <vendor> <library> <version>
# Layout:   ip_repo/<name>/hdl/*.{v,sv,vhd}  (top module/entity == <name>)
#           ip_repo/<name>/package.tcl       (optional hook, runs with the core opened as $core)
# component.xml and xgui/ are regenerated each time; keep customizations in package.tcl.
source [file join [file dirname [info script]] common.tcl]
fpga::init
lassign $::argv core_dir vendor library version
set name [file tail $core_dir]

create_project -in_memory -part [fpga::get part]
file delete -force [file join $core_dir component.xml] [file join $core_dir xgui]

ipx::infer_core -vendor $vendor -library $library -name $name -version $version \
    -taxonomy /UserIP -root_dir $core_dir $core_dir
set core [ipx::current_core]
set_property display_name $name $core
set_property description  "$name (packaged by fpga.py)" $core
set_property supported_families {artix7 Production kintex7 Production virtex7 Production zynq Production spartan7 Production aartix7 Production azynq Production} $core

set hook [file join $core_dir package.tcl]
if {[file exists $hook]} {
    fpga::log "running $hook"
    source $hook
}

ipx::create_xgui_files $core
ipx::update_checksums  $core
ipx::check_integrity   $core
ipx::save_core         $core
fpga::log "packaged $vendor:$library:$name:$version in $core_dir"
