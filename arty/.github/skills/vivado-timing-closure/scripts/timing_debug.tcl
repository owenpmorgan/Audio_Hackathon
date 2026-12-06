# Timing-debug reports from a checkpoint.
# usage: ./fpga.py tcl .github/skills/vivado-timing-closure/scripts/timing_debug.tcl \
#            --dcp build/checkpoints/post_route.dcp -- [max_paths]
# Writes build/reports/debug/*.rpt and prints a compact summary of the worst paths.
set ::max_paths [expr {[llength $::argv] ? [lindex $::argv 0] : 10}]
set out [file join [fpga::get build_dir] reports debug]
file mkdir $out

check_timing              -verbose -file [file join $out check_timing.rpt]
report_clocks                      -file [file join $out clocks.rpt]
report_clock_interaction  -delay_type min_max -significant_digits 3 -file [file join $out clock_interaction.rpt]
report_timing -delay_type max -max_paths $::max_paths -nworst 1 -sort_by slack -input_pins \
    -file [file join $out worst_setup_paths.rpt]
report_timing -delay_type min -max_paths $::max_paths -nworst 1 -sort_by slack -input_pins \
    -file [file join $out worst_hold_paths.rpt]
report_high_fanout_nets -timing -max_nets 20 -file [file join $out high_fanout.rpt]
report_exceptions                  -file [file join $out exceptions.rpt]
catch {report_cdc -details         -file [file join $out cdc.rpt]}
catch {report_design_analysis -logic_level_distribution -file [file join $out logic_levels.rpt]}

proc summarize {type} {
    puts "\n== worst [expr {$type eq "max" ? "setup" : "hold"}] paths =="
    puts [format "%9s %6s %7s  %-20s %-20s %s" slack levels route% from_clk to_clk "startpoint -> endpoint"]
    foreach p [get_timing_paths -delay_type $type -max_paths $::max_paths -nworst 1 -sort_by slack] {
        set dp [get_property DATAPATH_DELAY $p]
        set rd [get_property DATAPATH_NET_DELAY $p]
        set pct [expr {$dp > 0 ? round(100.0 * $rd / $dp) : 0}]
        puts [format "%9.3f %6s %6s%%  %-20s %-20s %s -> %s" \
            [get_property SLACK $p] [get_property LOGIC_LEVELS $p] $pct \
            [get_property STARTPOINT_CLOCK $p] [get_property ENDPOINT_CLOCK $p] \
            [get_property STARTPOINT_PIN $p] [get_property ENDPOINT_PIN $p]]
    }
}
summarize max
summarize min
puts "\nreports in $out"
