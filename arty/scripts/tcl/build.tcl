# Non-project (in-memory) build: sources -> synth -> impl -> bitstream (+XSA).
# extra tclargs: <stage: synth|impl|bit> <write_xsa: 0|1>
source [file join [file dirname [info script]] common.tcl]
fpga::init
lassign $::argv stage write_xsa
if {$stage eq ""} { set stage bit }
if {$write_xsa eq ""} { set write_xsa [fpga::get write_xsa 0] }

set name    [fpga::get name]
set top     [fpga::get top]
set build   [fpga::get build_dir]
set ckpt    [file join $build checkpoints]
set rpt     [file join $build reports]
set out     [file join $build out]
foreach d [list $ckpt $rpt $out] { fpga::mkdir_clean $d }

proc write_reports {rpt prefix} {
    report_timing_summary -max_paths 10 -report_unconstrained -file [file join $rpt ${prefix}_timing_summary.rpt]
    report_utilization -file [file join $rpt ${prefix}_utilization.rpt]
    report_utilization -hierarchical -file [file join $rpt ${prefix}_utilization_hier.rpt]
}

# Machine-readable summary consumed by `fpga.py check`.
proc write_summary {rpt stage} {
    set wns ""; set whs ""
    set p [get_timing_paths -quiet -delay_type max -max_paths 1]
    if {[llength $p]} { set wns [get_property SLACK $p] }
    set p [get_timing_paths -quiet -delay_type min -max_paths 1]
    if {[llength $p]} { set whs [get_property SLACK $p] }
    set fh [open [file join $rpt summary.json] w]
    puts $fh "{\"stage\": \"$stage\", \"wns\": [expr {$wns eq "" ? "null" : $wns}], \"whs\": [expr {$whs eq "" ? "null" : $whs}]}"
    close $fh
}

# ---------------------------------------------------------------- sources
fpga::open_project build
fpga::load_sources

# ---------------------------------------------------------------- synth
set generic_args {}
dict for {k v} [fpga::get generics {}] { lappend generic_args -generic "$k=$v" }
set include_args {}
if {[llength [fpga::get include_dirs {}]]} { set include_args [list -include_dirs [fpga::get include_dirs]] }

synth_design -top $top -part [fpga::get part] \
    -directive [fpga::get synth_directive Default] {*}$generic_args {*}$include_args
write_checkpoint -force [file join $ckpt post_synth.dcp]
write_reports $rpt post_synth
write_summary $rpt synth
if {$stage eq "synth"} { fpga::log "synthesis done"; exit 0 }

# ---------------------------------------------------------------- impl
opt_design   -directive [fpga::get opt_directive Default]
place_design -directive [fpga::get place_directive Default]
if {[fpga::get phys_opt 1]} { phys_opt_design }
write_checkpoint -force [file join $ckpt post_place.dcp]
route_design -directive [fpga::get route_directive Default]
write_checkpoint -force [file join $ckpt post_route.dcp]

write_reports $rpt post_route
report_route_status        -file [file join $rpt post_route_status.rpt]
report_drc                 -file [file join $rpt post_route_drc.rpt]
report_methodology         -file [file join $rpt post_route_methodology.rpt]
report_power               -file [file join $rpt post_route_power.rpt]
report_clock_utilization   -file [file join $rpt post_route_clock_utilization.rpt]
report_io                  -file [file join $rpt post_route_io.rpt]
write_summary $rpt route
if {$stage eq "impl"} { fpga::log "implementation done"; exit 0 }

# ---------------------------------------------------------------- bitstream
# Stamp the git hash into the bitstream USERID and the build time into USR_ACCESS.
set_property BITSTREAM.CONFIG.USERID     [format "0x%08X" [fpga::get git_hash32 0]] [current_design]
set_property BITSTREAM.CONFIG.USR_ACCESS TIMESTAMP [current_design]

set bit_args {}
if {[fpga::get bin_file 0]} { lappend bit_args -bin_file }
write_bitstream -force {*}$bit_args [file join $out $name.bit]
if {[llength [get_debug_cores -quiet]]} {
    write_debug_probes -force [file join $out $name.ltx]
}
if {$write_xsa} {
    write_hw_platform -fixed -include_bit -force [file join $out $name.xsa]
}
fpga::log "bitstream done: [file join $out $name.bit]"
