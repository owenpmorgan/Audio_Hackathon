`timescale 1ns / 1ps
// Self-checking testbench for diffvox_axis (I2S AXI4-Stream <-> diffvox_core adapter).
// A behavioural core model answers each sample_tick after CORE_LAT clocks with
// L = -x and R = x ^ 5A5A5A, so routing, the (L+R)/2 mono mix and the rebuilt output words
// can all be told apart from a passthrough. Covers effects mode, mono edge cases, bypass,
// bypass toggling (every pair all-dry or all-wet), random backpressure, back-to-back input,
// out-of-order beats, reset mid-output and the core timeout.
module tb_diffvox_axis;
    localparam real    CLK_PERIOD_NS  = 10.0;
    localparam integer TIMEOUT_CYCLES = 400000;
    localparam integer CORE_LAT       = 50;
    localparam integer CORE_TIMEOUT   = 200;
    localparam integer MAXQ           = 4096;

    reg clk = 1'b0;
    reg rst = 1'b1;
    always #(CLK_PERIOD_NS / 2) clk = ~clk;

    // ------------------------------------------------------------------ DUT
    reg  [31:0] s_tdata = 32'd0;
    reg  [2:0]  s_tid = 3'd0;
    reg         s_tvalid = 1'b0;
    wire        s_tready;
    wire [31:0] m_tdata;
    wire [2:0]  m_tid;
    wire        m_tvalid;
    reg         m_tready = 1'b1;
    reg         bypass = 1'b0;
    wire        sample_tick;
    wire signed [23:0] audio_in;
    reg         core_valid = 1'b0;
    reg  [23:0] core_l = 24'd0, core_r = 24'd0;

    diffvox_axis #(.CORE_TIMEOUT(CORE_TIMEOUT)) dut (
        .clk(clk), .rst(rst), .bypass_in(bypass),
        .s_axis_tdata(s_tdata), .s_axis_tid(s_tid), .s_axis_tvalid(s_tvalid), .s_axis_tready(s_tready),
        .m_axis_tdata(m_tdata), .m_axis_tid(m_tid), .m_axis_tvalid(m_tvalid), .m_axis_tready(m_tready),
        .sample_tick(sample_tick), .audio_in(audio_in),
        .core_valid(core_valid), .core_out_l(core_l), .core_out_r(core_r));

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
        repeat (TIMEOUT_CYCLES) @(posedge clk);
        $display("TEST FAILED (timeout after %0d cycles)", TIMEOUT_CYCLES);
        $finish;
    end

    // ------------------------------------------------------------------ models
    function [23:0] f_l(input [23:0] x); f_l = -x;              endfunction
    function [23:0] f_r(input [23:0] x); f_r = x ^ 24'h5A5A5A;  endfunction

    // Expected output word: input word with a new sample and even parity over [30:4].
    function [31:0] rebuild(input [31:0] w, input [23:0] s);
        rebuild = {^{w[30:28], s}, w[30:28], s, w[3:0]};
    endfunction

    // Input word as the I2S receiver makes it (parity over [30:4]).
    function [31:0] mkword(input [23:0] s, input [2:0] vuc, input [3:0] pre);
        mkword = {^{vuc, s}, vuc, s, pre};
    endfunction

    function [23:0] mono(input [23:0] l, input [23:0] r);
        reg signed [24:0] t;
        begin
            t = $signed({l[23], l}) + $signed({r[23], r});
            mono = t[24:1];                                 // floor((l + r) / 2)
        end
    endfunction

    // core model
    integer    mute = 0, lat_cnt = -1, ticks = 0;
    reg [23:0] core_x = 24'd0;
    reg [23:0] exp_mono = 24'd0;
    always @(posedge clk) begin
        core_valid <= 1'b0;
        if (sample_tick) begin
            ticks = ticks + 1;
            check(audio_in === exp_mono, "audio_in = (L+R)/2");
            core_x  = audio_in;
            lat_cnt = mute ? -1 : CORE_LAT;
        end else if (lat_cnt > 0) begin
            lat_cnt = lat_cnt - 1;
        end else if (lat_cnt == 0) begin
            core_valid <= 1'b1;
            core_l     <= f_l(core_x);
            core_r     <= f_r(core_x);
            lat_cnt    = -1;
        end
    end

    // ------------------------------------------------------------------ scoreboard
    // mode: 0 = wet, 1 = dry, 2 = either (but the whole pair the same way)
    reg [31:0] q_l [0:MAXQ-1];
    reg [31:0] q_r [0:MAXQ-1];
    reg [23:0] q_m [0:MAXQ-1];
    integer    q_mode [0:MAXQ-1];
    integer    q_wr = 0, q_rd = 0, beats = 0, n_wet = 0, n_dry = 0;
    reg [31:0] got_l;
    reg        wet_ok, dry_ok;

    task expect_pair(input [31:0] l, input [31:0] r, input integer mode);
        begin
            q_l[q_wr] = l; q_r[q_wr] = r; q_m[q_wr] = mono(l[27:4], r[27:4]); q_mode[q_wr] = mode;
            q_wr = q_wr + 1;
        end
    endtask

    always @(posedge clk) begin
        if (m_tvalid && m_tready) begin
            check(m_tid === beats[0], "beats alternate tid 0 (L), 1 (R)");
            if (!beats[0]) begin
                got_l = m_tdata;
            end else begin
                check(q_rd < q_wr, "no output pair without an input pair");
                if (q_rd < q_wr) begin
                    wet_ok = got_l === rebuild(q_l[q_rd], f_l(q_m[q_rd])) &&
                             m_tdata === rebuild(q_r[q_rd], f_r(q_m[q_rd]));
                    dry_ok = got_l === q_l[q_rd] && m_tdata === q_r[q_rd];
                    case (q_mode[q_rd])
                        0: check(wet_ok, "wet pair = core L/R in rebuilt words");
                        1: check(dry_ok, "dry pair = input words unchanged");
                        default: check(wet_ok || dry_ok, "pair all-wet or all-dry");
                    endcase
                    if (!(wet_ok || dry_ok))
                        $display("  pair %0d: got %08h %08h, in %08h %08h", q_rd, got_l, m_tdata,
                                 q_l[q_rd], q_r[q_rd]);
                    if (wet_ok) n_wet = n_wet + 1; else n_dry = n_dry + 1;
                    q_rd = q_rd + 1;
                end
            end
            beats = beats + 1;
        end
    end

    // ------------------------------------------------------------------ stimulus
    reg bp_en = 1'b0;
    always @(posedge clk) m_tready <= bp_en ? ($random & 1) : 1'b1;

    task send_beat(input [2:0] id, input [31:0] d);
        begin
            s_tid <= id; s_tdata <= d; s_tvalid <= 1'b1;
            @(posedge clk);
            while (!s_tready) @(posedge clk);
            s_tvalid <= 1'b0;
        end
    endtask

    // A frame from the receiver; mode as in the scoreboard, gap = idle clocks after it.
    task send_pair(input [23:0] l, input [23:0] r, input integer mode, input integer gap);
        reg [31:0] wl, wr;
        begin
            wl = mkword(l, $random, ($random & 1) ? 4'h1 : 4'h2);
            wr = mkword(r, $random, 4'h3);
            send_beat(3'd0, wl);
            exp_mono = mono(l, r);                          // the tick for this pair comes after R
            send_beat(3'd1, wr);
            expect_pair(wl, wr, mode);
            repeat (gap) @(posedge clk);
        end
    endtask

    task drain;
        begin
            while (q_rd < q_wr) @(posedge clk);
            repeat (5) @(posedge clk);
        end
    endtask

    integer i, ticks0, wet0;
    reg [31:0] wl;

    initial begin
        repeat (3) @(posedge clk);
        check(m_tvalid === 1'b0, "no output during reset");
        repeat (2) @(posedge clk);
        rst <= 1'b0;
        @(posedge clk);
        check(s_tready === 1'b1, "ready for input after reset");

        // 1. effects mode, mono edge cases
        send_pair(24'h7FFFFF, 24'h7FFFFF, 0, 10);           // max + max
        send_pair(24'h800000, 24'h800000, 0, 10);           // min + min
        send_pair(24'h7FFFFF, 24'h800000, 0, 10);           // max + min = -1 -> -1/2 floors to -1
        send_pair(24'hFFFFFF, 24'h000000, 0, 10);           // -1 + 0
        send_pair(24'h000001, 24'h000000, 0, 10);           // 1 + 0 -> 0
        send_pair(24'h123456, 24'hFEDCBA, 0, 10);
        // 2. random, back-to-back (input waits while the core works), then with gaps
        for (i = 0; i < 40; i = i + 1) send_pair($random, $random, 0, 0);
        for (i = 0; i < 20; i = i + 1) send_pair($random, $random, 0, $random & 255);
        drain;
        check(ticks == q_wr, "one sample_tick per wet pair");
        check(n_wet == q_wr && n_dry == 0, "every pair so far wet");

        // 3. random backpressure from the transmitter
        bp_en = 1'b1;
        for (i = 0; i < 60; i = i + 1) send_pair($random, $random, 0, $random & 7);
        drain;
        bp_en = 1'b0;

        // 4. bypass: input words unchanged, no ticks
        bypass <= 1'b1;
        repeat (4) @(posedge clk);
        ticks0 = ticks;
        for (i = 0; i < 20; i = i + 1) send_pair($random, $random, 1, $random & 15);
        drain;
        check(ticks == ticks0, "no sample_tick in bypass");

        // 5. toggle bypass at random times: each pair all-dry or all-wet, never mixed
        wet0 = n_wet;
        fork
            begin
                bp_en = 1'b1;
                for (i = 0; i < 200; i = i + 1) send_pair($random, $random, 2, $random & 31);
                drain;
                bp_en = 1'b0;
            end
            begin : toggler
                repeat (300) begin
                    repeat ($random & 63) @(posedge clk);
                    bypass <= ~bypass;
                end
            end
        join
        check(n_wet > wet0 + 20, "toggling: some pairs wet");
        bypass <= 1'b0;
        repeat (4) @(posedge clk);

        // 6. out-of-order beats: lone R dropped, repeated L restarts the pair, bad tid resyncs
        send_beat(3'd1, mkword(24'h111111, 0, 4'h3));
        send_pair(24'h222222, 24'h333333, 0, 5);
        send_beat(3'd0, mkword(24'h444444, 0, 4'h2));       // replaced by the next L
        send_pair(24'h555555, 24'h666666, 0, 5);
        send_beat(3'd0, mkword(24'h777777, 0, 4'h2));
        send_beat(3'd5, 32'hDEADBEEF);                     // not a channel we know: start over
        send_pair(24'h888888, 24'h999999, 0, 5);
        drain;
        check(q_rd == q_wr && beats == 2 * q_wr, "no extra or missing beats");

        // 7. reset while an output beat is waiting: the pair is discarded, then normal again
        m_tready <= 1'b0;
        bp_en = 1'b0;
        force m_tready = 1'b0;
        send_beat(3'd0, mkword(24'h0ABCDE, 0, 4'h2));
        exp_mono = mono(24'h0ABCDE, 24'h012345);
        send_beat(3'd1, mkword(24'h012345, 0, 4'h3));
        repeat (CORE_LAT + 10) @(posedge clk);
        check(m_tvalid === 1'b1, "output held while tready low");
        rst <= 1'b1;
        @(posedge clk);
        @(posedge clk);
        check(m_tvalid === 1'b0, "reset drops the waiting output");
        rst <= 1'b0;
        release m_tready;
        @(posedge clk);
        send_pair(24'h00F00F, 24'h0F00F0, 0, 5);
        drain;

        // 8. core never answers: dry pair after CORE_TIMEOUT clocks
        mute = 1;
        send_pair(24'h345678, 24'h654321, 1, 0);
        drain;
        mute = 0;
        send_pair(24'h0000AA, 24'h0000BB, 0, 0);
        drain;

        check(q_rd == q_wr && beats == 2 * q_wr, "all expected pairs received");
        $display("%0d pairs checked (%0d wet, %0d dry), %0d sample_ticks", q_rd, n_wet, n_dry, ticks);
        finish_test;
    end
endmodule
