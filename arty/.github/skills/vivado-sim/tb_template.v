`timescale 1ns / 1ps
// Self-checking testbench template for `./fpga.py sim <tb>`.
// Contract with fpga.py: print "TEST PASSED" exactly once on success; anything printing
// "TEST FAILED", "Error:" or "Fatal:" (or never printing TEST PASSED) is a failure.
// Copy to sim/tb/tb_<dut>.v, rename the module, and replace the DUT/stimulus sections.
module tb_template;
    localparam real    CLK_PERIOD_NS = 10.0;
    localparam integer TIMEOUT_CYCLES = 100000;

    reg clk = 1'b0;
    reg rst = 1'b1;
    always #(CLK_PERIOD_NS / 2) clk = ~clk;

    // ------------------------------------------------------------------ DUT
    // Shrink counters/timeouts through parameters so simulations stay short.
    // my_dut #(.CNT_BITS(4)) dut (.clk(clk), .rst(rst), ...);

    // ------------------------------------------------------------------ checking
    integer errors = 0;
    integer checks = 0;

    task check(input cond, input [8*64-1:0] what);
        begin
            checks = checks + 1;
            if (!cond) begin
                errors = errors + 1;
                $display("[%0t] CHECK FAILED: %0s", $time, what);
            end
        end
    endtask

    task finish_test;
        begin
            if (errors == 0 && checks > 0)
                $display("TEST PASSED (%0d checks)", checks);
            else
                $display("TEST FAILED (%0d/%0d checks failed)", errors, checks);
            $finish;
        end
    endtask

    // Watchdog: a hung test must fail, not run forever.
    initial begin
        repeat (TIMEOUT_CYCLES) @(posedge clk);
        $display("TEST FAILED (timeout after %0d cycles)", TIMEOUT_CYCLES);
        $finish;
    end

    // ------------------------------------------------------------------ stimulus
    initial begin
        repeat (5) @(posedge clk);
        rst <= 1'b0;

        // Drive inputs with nonblocking assignments on clock edges, then check outputs:
        // @(posedge clk); check(dut_out == 8'h00, "output idle after reset");

        finish_test;
    end
endmodule
