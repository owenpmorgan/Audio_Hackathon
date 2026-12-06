`timescale 1ns / 1ps
// End-to-end testbench for top: Pmod I2S2 audio through diffvox_axis/diffvox_core.
//  - Models the CS5343 A/D in I2S slave mode: shifts known 24-bit L/R samples out on rx_data,
//    clocked by the FPGA's rx_sclk/rx_lrck (MSB one SCLK after the LRCK edge, 32-bit slots).
//  - Models the CS4344 D/A: decodes tx_data with tx_sclk/tx_lrck.
//  - Checks: config done without error, MCLK ~11.2896 MHz, SCLK = MCLK/4, 64 SCLK per LRCK frame.
//  - Phase 1, bypass (sw0 = 1): the D/A receives the A/D samples unchanged, in order and on the
//    right channel; this also measures the latency used by the later phases.
//  - Phase 2, effects on with the power-up coefficients (PEQ passthrough, delay of 1 sample
//    with unity gains): L = R = (L+R)/2 of the previous A/D frame.
//  - Phase 3, a coefficient frame over the UART (sim/tb/diffvox_test_frame.v, PEQ gain -1.0,
//    same 1-sample delay): ACK 0x06, frames_ok = 1, then L = R = -(L+R)/2 of the previous frame.
// fpga.py treats the run as passed only if "TEST PASSED" is printed and no Error/Fatal occurs.
module tb_top;
    localparam integer MAX_FRAMES   = 1024;
    localparam integer P1_FRAMES    = 220;  // > 192 so one AES3 block boundary (Z preamble) is covered
    localparam integer MIN_MATCHED  = 8;
    localparam integer MAX_LATENCY  = 20;   // frames; the TX FIFO (C_DEPTH=64) pre-fills to ~16
    localparam integer FX_FRAMES    = 40;   // frames checked in each effects phase
    localparam integer UART_CLKS    = 8;    // axi_clk clocks per UART bit (the build uses 108)
    localparam real    UART_BIT_NS  = UART_CLKS * 10.0;
    localparam real    TIMEOUT_NS   = 20_000_000.0;

    reg clk = 1'b0;
    reg rst_n = 1'b0;
    always #5 clk = ~clk;  // 100 MHz

    wire [3:0] led;
    wire led0_g, led1_b, uart_rxd_out;
    reg  sw0 = 1'b1;          // phase 1: bypass
    reg  uart_txd_in = 1'b1;  // UART idle
    wire tx_mclk, tx_lrck, tx_sclk, tx_data;
    wire rx_mclk, rx_lrck, rx_sclk;
    reg  rx_data = 1'b0;

    top #(.UART_CLKS_PER_BIT(UART_CLKS)) dut (
        .CLK100MHZ (clk),
        .ck_rst    (rst_n),
        .led       (led),
        .led0_g       (led0_g),
        .led1_b       (led1_b),
        .sw0          (sw0),
        .uart_txd_in  (uart_txd_in),
        .uart_rxd_out (uart_rxd_out),
        .tx_mclk   (tx_mclk),
        .tx_lrck   (tx_lrck),
        .tx_sclk   (tx_sclk),
        .tx_data   (tx_data),
        .rx_mclk   (rx_mclk),
        .rx_lrck   (rx_lrck),
        .rx_sclk   (rx_sclk),
        .rx_data   (rx_data)
    );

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

    initial begin
        #(TIMEOUT_NS);
        $display("TEST FAILED (timeout after %0.0f ns)", TIMEOUT_NS);
        $finish;
    end

    // ------------------------------------------------------------------ A/D model (I2S slave)
    function [23:0] sample_l(input integer n);
        sample_l = n * 24'h9E3779;
    endfunction
    function [23:0] sample_r(input integer n);
        sample_r = ~sample_l(n) ^ 24'h00F00F;
    endfunction

    integer    adc_frame = 0;   // number of the frame being sent (starts at 1)
    integer    adc_pos   = 32;
    reg        adc_lrck_q = 1'b0;
    reg        adc_started = 1'b0;
    reg [23:0] adc_shreg = 24'd0;

    always @(posedge rx_sclk) begin
        if (rx_lrck !== adc_lrck_q) begin
            adc_lrck_q = rx_lrck;
            adc_pos    = 0;
            if (rx_lrck === 1'b0) begin
                adc_started = 1'b1;
                adc_frame   = adc_frame + 1;
            end
            adc_shreg = (rx_lrck === 1'b0) ? sample_l(adc_frame) : sample_r(adc_frame);
        end
    end
    always @(negedge rx_sclk) begin
        if (adc_started && adc_pos < 24) begin
            rx_data <= adc_shreg[23 - adc_pos];
            adc_pos  = adc_pos + 1;
        end else begin
            rx_data <= 1'b0;
        end
    end

    // ------------------------------------------------------------------ D/A model (I2S slave)
    reg [23:0] dac_l [0:MAX_FRAMES-1];
    reg [23:0] dac_r [0:MAX_FRAMES-1];
    integer    dac_frames = 0;
    integer    dac_pos    = 32;
    reg        dac_lrck_q = 1'b0;
    reg        dac_seen_l = 1'b0;
    reg [23:0] dac_shreg  = 24'd0;

    always @(posedge tx_sclk) begin
        if (tx_lrck !== dac_lrck_q) begin
            dac_lrck_q = tx_lrck;
            dac_pos    = 0;       // this edge samples the I2S one-bit delay slot
        end else begin
            dac_pos = dac_pos + 1;
            if (dac_pos <= 24) dac_shreg = {dac_shreg[22:0], tx_data};
            if (dac_pos == 24 && dac_frames < MAX_FRAMES) begin
                if (tx_lrck === 1'b0) begin
                    dac_l[dac_frames] = dac_shreg;
                    dac_seen_l = 1'b1;
                end else if (dac_seen_l) begin
                    dac_r[dac_frames] = dac_shreg;
                    dac_frames = dac_frames + 1;
                end
            end
        end
    end

    // ------------------------------------------------------------------ clock measurement
    task measure_period(input integer which, output real period);
        realtime t0;
        begin
            case (which)
                0: begin @(posedge tx_mclk); t0 = $realtime; repeat (64) @(posedge tx_mclk); end
                1: begin @(posedge rx_mclk); t0 = $realtime; repeat (64) @(posedge rx_mclk); end
                2: begin @(posedge tx_sclk); t0 = $realtime; repeat (64) @(posedge tx_sclk); end
                3: begin @(posedge rx_sclk); t0 = $realtime; repeat (64) @(posedge rx_sclk); end
                4: begin @(posedge tx_lrck); t0 = $realtime; repeat (4)  @(posedge tx_lrck); end
                default: begin @(posedge rx_lrck); t0 = $realtime; repeat (4) @(posedge rx_lrck); end
            endcase
            period = ($realtime - t0) / ((which >= 4) ? 4.0 : 64.0);
        end
    endtask

    function within(input real v, input real target, input real tol);
        within = (v > target - tol) && (v < target + tol);
    endfunction

    // ------------------------------------------------------------------ DiffVox expectations
    // (L+R)/2 as diffvox_axis computes it (floor), and the -1.0 gain of the test frame
    // (-2^23 saturates to 2^23 - 1 in biquad_cascade). Both effects phases run the delay at
    // D = 1, so D/A frame jj carries the result for A/D frame jj + offset - 1.
    function [23:0] mono(input integer n);
        reg [23:0] l, r;
        reg signed [24:0] t;
        begin
            l = sample_l(n);
            r = sample_r(n);
            t = $signed({l[23], l}) + $signed({r[23], r});
            mono = t[24:1];
        end
    endfunction
    function [23:0] neg_sat(input [23:0] x);
        neg_sat = (x == 24'h800000) ? 24'h7FFFFF : -x;
    endfunction

    // Check FX_FRAMES D/A frames from first_j on, at the latency measured in phase 1.
    // mode 1: L = R = mono, mode 2: L = R = -mono, both of the previous A/D frame.
    task check_fx_window(input integer first_j, input integer mode, input [8*48-1:0] what);
        integer jj, ok, bad;
        reg [23:0] e;
        begin
            ok = 0; bad = 0;
            for (jj = first_j; jj < first_j + FX_FRAMES; jj = jj + 1) begin
                e = (mode == 1) ? mono(jj + offset - 1) : neg_sat(mono(jj + offset - 1));
                if (dac_l[jj] == e && dac_r[jj] == e) begin
                    ok = ok + 1;
                end else begin
                    bad = bad + 1;
                    if (bad <= 5)
                        $display("frame %0d (A/D %0d) mismatch, mode %0d: got L=%06h R=%06h exp %06h", jj,
                                 jj + offset - 1, mode, dac_l[jj], dac_r[jj], e);
                end
            end
            $display("%0s: D/A frames %0d..%0d, %0d matched, %0d mismatched", what, first_j,
                     first_j + FX_FRAMES - 1, ok, bad);
            check(ok == FX_FRAMES, what);
        end
    endtask

    // ------------------------------------------------------------------ UART (Pi side)
    reg [7:0] uart_reply = 8'h00;
    integer   uart_replies = 0;
    integer   ub;
    always @(negedge uart_rxd_out) begin
        if (rst_n === 1'b1) begin
            #(UART_BIT_NS * 1.5);
            for (ub = 0; ub < 8; ub = ub + 1) begin
                uart_reply[ub] = uart_rxd_out;
                #(UART_BIT_NS);
            end
            uart_replies = uart_replies + 1;
        end
    end

    task uart_send(input [7:0] b);
        integer i;
        begin
            uart_txd_in = 1'b0; #(UART_BIT_NS);
            for (i = 0; i < 8; i = i + 1) begin
                uart_txd_in = b[i]; #(UART_BIT_NS);
            end
            uart_txd_in = 1'b1; #(UART_BIT_NS);
        end
    endtask

    reg  [15:0] frame_idx = 16'd0;
    wire [7:0]  frame_byte;
    wire [15:0] frame_len;
    diffvox_test_frame u_frame (.idx(frame_idx), .data(frame_byte), .len(frame_len));


    // ------------------------------------------------------------------ stimulus
    real p_txm, p_rxm, p_txs, p_rxs, p_txl, p_rxl;
    integer j, k, offset, matched, mismatched, p1_end, d0;
    reg     found;

    initial begin
        #200 rst_n = 1'b1;

        wait (led[0] === 1'b1);
        $display("[%0t] MMCM locked", $time);
        wait (led[1] === 1'b1);
        $display("[%0t] I2S init done, error=%b", $time, led[2]);
        check(led[2] === 1'b0, "AXI-Lite init completed without error");

        measure_period(0, p_txm);
        measure_period(1, p_rxm);
        measure_period(2, p_txs);
        measure_period(3, p_rxs);
        measure_period(4, p_txl);
        measure_period(5, p_rxl);
        $display("MCLK tx/rx %0.3f/%0.3f ns, SCLK tx/rx %0.3f/%0.3f ns, LRCK tx/rx %0.1f/%0.1f ns",
                 p_txm, p_rxm, p_txs, p_rxs, p_txl, p_rxl);
        // 11.2896 MHz -> 88.577 ns; 2.8224 MHz -> 354.31 ns; 44.1 kHz -> 22675.7 ns
        check(within(p_txm, 88.577, 0.05),   "tx MCLK ~11.2896 MHz");
        check(within(p_rxm, 88.577, 0.05),   "rx MCLK ~11.2896 MHz");
        check(within(p_txs, 4.0 * p_txm, 0.5), "tx SCLK = MCLK/4");
        check(within(p_rxs, 4.0 * p_rxm, 0.5), "rx SCLK = MCLK/4");
        check(within(p_txl, 64.0 * p_txs, 1.0), "tx LRCK = SCLK/64");
        check(within(p_rxl, 64.0 * p_rxs, 1.0), "rx LRCK = SCLK/64");
        check(within(p_txl, 22675.7, 5.0),   "tx Fs ~44.1 kHz");

        wait (dac_frames >= P1_FRAMES);
        p1_end = dac_frames;

        // Find the first D/A frame carrying A/D data, then require every later frame to match.
        found = 1'b0;
        offset = 0;
        matched = 0;
        mismatched = 0;
        for (j = 0; j < p1_end; j = j + 1) begin
            if (!found) begin
                for (k = 1; k <= adc_frame && !found; k = k + 1)
                    if (dac_l[j] == sample_l(k) && dac_r[j] == sample_r(k)) begin
                        found = 1'b1;
                        offset = k - j;
                    end
                if (found)
                    $display("D/A frame %0d carries A/D frame %0d (latency %0d frames)",
                             j, j + offset, -offset);
            end
            if (found) begin
                if (dac_l[j] == sample_l(j + offset) && dac_r[j] == sample_r(j + offset)) begin
                    matched = matched + 1;
                end else begin
                    mismatched = mismatched + 1;
                    $display("frame %0d mismatch: got L=%06h R=%06h exp L=%06h R=%06h", j,
                             dac_l[j], dac_r[j], sample_l(j + offset), sample_r(j + offset));
                end
            end
        end
        $display("%0d D/A frames decoded, %0d matched, %0d mismatched", p1_end, matched, mismatched);
        check(found, "A/D samples appear at the D/A");
        check(matched >= MIN_MATCHED, "enough consecutive frames passed through");
        check(found && -offset <= MAX_LATENCY, "passthrough latency within MAX_LATENCY frames");
        check(mismatched == 0, "every frame after lock matches (order, channel, data)");

        // Phase 2: effects on, power-up coefficients (PEQ passthrough, 1-sample delay)
        // -> L = R = (L+R)/2, one frame late
        sw0 = 1'b0;
        d0 = dac_frames + MAX_LATENCY + 4;
        wait (dac_frames >= d0 + FX_FRAMES);
        check_fx_window(d0, 1, "effects on, power-up: L = R = (L+R)/2 [n-1]");

        // Phase 3: load the -1.0 gain frame over the UART
        check(dut.frames_ok == 16'd0, "no coefficient frame before phase 3");
        $display("[%0t] sending %0d-byte coefficient frame", $time, frame_len);
        for (k = 0; k < frame_len; k = k + 1) begin
            frame_idx = k;
            #1 uart_send(frame_byte);
        end
        wait (uart_replies >= 1);
        $display("[%0t] UART reply %02h", $time, uart_reply);
        check(uart_replies == 1 && uart_reply == 8'h06, "frame answered with ACK (0x06)");
        check(dut.frames_ok == 16'd1, "frames_ok = 1 after the frame");
        d0 = dac_frames + MAX_LATENCY + 4;
        wait (dac_frames >= d0 + FX_FRAMES);
        check_fx_window(d0, 2, "loaded frame: L = R = -(L+R)/2 [n-1]");

        finish_test;
    end
endmodule
