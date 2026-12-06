`timescale 1ns / 1ps
// Connects the I2S AXI4-Stream (i2s_rx -> i2s_tx, both on axi_clk) to diffvox_core.
//
// Stream format (Xilinx I2S receiver/transmitter, 24-bit, measured in simulation):
//   tid 0 = left, 1 = right, one L/R pair per frame (L then R).
//   tdata[27:4] = signed 24-bit sample, [3:0] = AES3-style preamble, [30:28] = V/U/C,
//   [31] = even parity over [30:4].
//
// Per frame: collect L and R, send (L+R)/2 to the core with a one-clock sample_tick, and
// when the core answers send its L/R results to the transmitter. Each output beat keeps
// the non-sample bits of its input beat and gets a recomputed parity bit.
// bypass (async, e.g. a switch) is synchronised and sampled once per pair, so a frame is
// never half dry, half wet; in bypass the input words pass through unchanged.
// If the core doesn't answer within CORE_TIMEOUT clocks the dry pair is sent instead, so
// the audio can't stall.
module diffvox_axis #(
    parameter integer CORE_TIMEOUT = 1023        // clocks; the PEQ answers in ~50
) (
    input  wire               clk,
    input  wire               rst,               // synchronous, active high
    input  wire               bypass_in,         // asynchronous

    input  wire [31:0]        s_axis_tdata,      // from i2s_rx
    input  wire [2:0]         s_axis_tid,
    input  wire               s_axis_tvalid,
    output wire               s_axis_tready,

    output wire [31:0]        m_axis_tdata,      // to i2s_tx
    output wire [2:0]         m_axis_tid,
    output wire               m_axis_tvalid,
    input  wire               m_axis_tready,

    output reg                sample_tick,       // to diffvox_core
    output reg  signed [23:0] audio_in,
    input  wire               core_valid,        // from diffvox_core
    input  wire signed [23:0] core_out_l,
    input  wire signed [23:0] core_out_r
);
    localparam [2:0] S_L = 3'd0, S_R = 3'd1, S_RUN = 3'd2, S_OUT_L = 3'd3, S_OUT_R = 3'd4;

    reg  [2:0]  state = S_L;
    reg  [31:0] word_l = 32'd0, word_r = 32'd0;
    reg  [23:0] y_l = 24'd0, y_r = 24'd0;
    reg         dry = 1'b1;
    reg  [15:0] wait_cnt = 16'd0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] bypass_sync = 2'b00;

    wire signed [24:0] sum = $signed(word_l[27:4]) + $signed(s_axis_tdata[27:4]);

    function [31:0] with_sample(input [31:0] w, input [23:0] s);
        reg [31:0] t;
        begin
            t = {w[31:28], s, w[3:0]};
            t[31] = ^t[30:4];
            with_sample = t;
        end
    endfunction

    assign s_axis_tready = (state == S_L) || (state == S_R);
    assign m_axis_tvalid = (state == S_OUT_L) || (state == S_OUT_R);
    assign m_axis_tid    = (state == S_OUT_R) ? 3'd1 : 3'd0;
    assign m_axis_tdata  = (state == S_OUT_R) ? (dry ? word_r : with_sample(word_r, y_r))
                                              : (dry ? word_l : with_sample(word_l, y_l));

    always @(posedge clk) begin
        bypass_sync <= {bypass_sync[0], bypass_in};
        sample_tick <= 1'b0;

        if (rst) begin
            state <= S_L;
        end else begin
            case (state)
                S_L:
                    if (s_axis_tvalid && s_axis_tid == 3'd0) begin
                        word_l <= s_axis_tdata;
                        state  <= S_R;
                    end
                S_R:
                    if (s_axis_tvalid) begin
                        if (s_axis_tid == 3'd1) begin
                            word_r <= s_axis_tdata;
                            if (bypass_sync[1]) begin
                                dry   <= 1'b1;
                                state <= S_OUT_L;
                            end else begin
                                audio_in    <= sum[24:1];
                                sample_tick <= 1'b1;
                                wait_cnt    <= 16'd0;
                                state       <= S_RUN;
                            end
                        end else if (s_axis_tid == 3'd0) begin
                            word_l <= s_axis_tdata;       // a new left: restart the pair
                        end else begin
                            state <= S_L;
                        end
                    end
                S_RUN:
                    if (core_valid) begin
                        y_l   <= core_out_l;
                        y_r   <= core_out_r;
                        dry   <= 1'b0;
                        state <= S_OUT_L;
                    end else if (wait_cnt == CORE_TIMEOUT) begin
                        dry   <= 1'b1;
                        state <= S_OUT_L;
                    end else begin
                        wait_cnt <= wait_cnt + 16'd1;
                    end
                S_OUT_L:
                    if (m_axis_tready) state <= S_OUT_R;
                S_OUT_R:
                    if (m_axis_tready) state <= S_L;
                default:
                    state <= S_L;
            endcase
        end
    end
endmodule
