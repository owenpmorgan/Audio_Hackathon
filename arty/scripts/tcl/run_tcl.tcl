# Run an arbitrary Tcl script with the fpga:: library loaded, in a chosen context.
# extra tclargs: <context: memory|project|dcp> <target> <script> [script args...]
#   memory  : in-memory project with the configured part and ip_repo (target ignored)
#   project : open the disposable GUI project (target = .xpr)
#   dcp     : open a design checkpoint (target = .dcp)
# Inside the script: $::argv holds the script args (relative paths resolve against the
# caller's cwd), fpga::get gives project config, and fpga::create_ip works (memory context
# puts IP output under build/tcl/ip). Block designs are not supported in memory context.
source [file join [file dirname [info script]] common.tcl]
fpga::init
lassign $::argv context target script
set ::argv [lrange $::argv 3 end]
set ::argc [llength $::argv]

switch -- $context {
    memory {
        create_project -in_memory -part [fpga::get part]
        if {[fpga::get board_part ""] ne ""} {
            set_property board_part [fpga::get board_part] [current_project]
        }
        if {[llength [fpga::get ip_repo {}]]} {
            set_property ip_repo_paths [fpga::get ip_repo] [current_project]
        }
        update_ip_catalog
        set scratch [file join [fpga::get build_dir] tcl]
        fpga::mkdir_clean $scratch
        set ::fpga::mode build
        set ::fpga::ip_dir [file join $scratch ip]
        file mkdir $::fpga::ip_dir
    }
    project { open_project $target }
    dcp     { open_checkpoint $target }
    default { error "unknown context '$context'" }
}

# Resolve relative paths in script arguments against the caller's directory.
cd [fpga::get caller_cwd [pwd]]

fpga::log "running [file tail $script] ($context)"
source $script
