The vivado folder does not update with the project changing, if the project changes (new files etc.) open a terminal and run, file changes shouldn't be a problem as Vivado picks up whatever the raw vhd is anyway:


cd ~/Programming/Projects/"Hackathon 2026"/DiffVox_FPGA
vivado -mode batch -source synth/create_project.tcl
vivado vivado/diffvox.xpr

Pinout;


