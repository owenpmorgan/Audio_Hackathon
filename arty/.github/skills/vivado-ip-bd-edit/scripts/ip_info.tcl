# Inspect an IP configuration without the GUI: create it in memory, apply CONFIG values,
# and print parameters with their resolved value, source and allowed values.
# usage: ./fpga.py tcl .github/skills/vivado-ip-bd-edit/scripts/ip_info.tcl -- \
#            <vlnv | src/ip/<name>.tcl> [CONFIG.X=value ...] [--all] [--grep PATTERN] [--template] [--name N]
#   <vlnv>            e.g. xilinx.com:ip:clk_wiz:6.0
#   src/ip/<n>.tcl    load an existing IP script, then apply the overrides on top
#   --all             also list parameters still at their default
#   --grep PATTERN    only parameters whose name matches the glob (e.g. "*CLKOUT*")
#   --template        also print the HDL instantiation template (port list) for this configuration
#   --name N          module name used for a <vlnv> target (default ip_info_0)
# Shows USER values plus DERIVED ones (differ from an unconfigured instance, e.g. MMCM
# dividers, achieved jitter), so a configuration can be checked before it goes into src/ip/.
# Must run in the memory context (no --project/--dcp).
set target [lindex $::argv 0]
set show_all 0
set want_template 0
set ip_name ip_info_0
set pattern *
set overrides {}
for {set i 1} {$i < [llength $::argv]} {incr i} {
    set a [lindex $::argv $i]
    switch -glob -- $a {
        --all  { set show_all 1 }
        --template { set want_template 1 }
        --name { incr i; set ip_name [lindex $::argv $i] }
        --grep { incr i; set pattern [lindex $::argv $i] }
        *=*    {
            set eq [string first = $a]
            set k [string range $a 0 [expr {$eq - 1}]]
            if {![string match CONFIG.* $k]} { set k CONFIG.$k }
            lappend overrides $k [string range $a [expr {$eq + 1}] end]
        }
        default { error "unexpected argument '$a'" }
    }
}

if {[file isfile $target]} {
    set before [get_ips -quiet]
    source $target
    set ip ""
    foreach x [get_ips] { if {$x ni $before} { set ip $x } }
} else {
    set ip [fpga::create_ip $target $ip_name {}]
}
if {[llength $overrides] && [catch {set_property -dict $overrides $ip} err]} {
    puts "\n== set_property FAILED ==\n$err"
    exit 1
}

puts "\n== [get_property IPDEF $ip] as '[get_property NAME $ip]' =="
# An unconfigured instance reveals derived parameters (Vivado reports them as DEFAULT too).
set ref [::create_ip -vlnv [get_property IPDEF $ip] -module_name ip_info_ref -dir $::fpga::ip_dir]
set ref [get_ips ip_info_ref]
puts [format "%-42s %-22s %-8s %-14s %s" parameter value source "unconfigured" "allowed values"]
foreach p [lsort [list_property $ip CONFIG.*]] {
    if {[string match "*.*.*" $p] || ![string match -nocase $pattern $p]} { continue }
    set val [get_property $p $ip]
    set base [get_property -quiet $p $ref]
    set src [expr {[string toupper [get_property -quiet $p.value_src $ip]] eq "USER" ? "USER" : \
                   ($val ne $base ? "DERIVED" : "default")}]
    if {!$show_all && $src eq "default"} { continue }
    set range ""
    catch {set range [list_property_value $p $ip]}
    if {[string length $range] > 50} { set range "[string range $range 0 46]..." }
    puts [format "%-42s %-22s %-8s %-14s %s" $p $val $src $base $range]
}
puts "\n(USER = stored by export; DERIVED = computed by the IP from USER values; --all also lists defaults)"

if {$want_template} {
    generate_target instantiation_template $ip
    set dir [file dirname [get_property IP_FILE $ip]]
    set name [get_property NAME $ip]
    foreach ext {veo vho} {
        set f [file join $dir $name.$ext]
        if {![file exists $f]} { continue }
        set fh [open $f r]; set body [read $fh]; close $fh
        # Drop the license banner; keep the instantiation itself.
        set start [string first "//----------- Begin Cut here" $body]
        if {$start < 0} { set start [string first "-- Begin Cut here" $body] }
        puts "\n== instantiation template ($ext) ==\n[string trim [string range $body [expr {max($start,0)}] end]]"
    }
}
