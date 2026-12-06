`timescale 1ns / 1ps
// One-shot AXI4-Lite master: after reset it performs the NUM_WRITES register
// writes listed in init_addr()/init_data(), one at a time, then raises done.
// error is set if any write returns a non-OKAY response (the sequence still completes).
module axil_init #(
    parameter [31:0] RX_BASE = 32'h0000_0000,  // i2s_receiver
    parameter [31:0] TX_BASE = 32'h0001_0000,  // i2s_transmitter
    // SCLK = MCLK / (2 * SCLK_DIV): 11.2896 MHz / 4 = 2.8224 MHz -> 44.1 kHz with 64 SCLK/frame
    parameter [3:0]  SCLK_DIV = 4'd2
) (
    input  wire        aclk,
    input  wire        aresetn,

    output reg  [31:0] m_axi_awaddr,
    output reg         m_axi_awvalid,
    input  wire        m_axi_awready,
    output reg  [31:0] m_axi_wdata,
    output wire [3:0]  m_axi_wstrb,
    output reg         m_axi_wvalid,
    input  wire        m_axi_wready,
    input  wire [1:0]  m_axi_bresp,
    input  wire        m_axi_bvalid,
    output reg         m_axi_bready,
    output wire [31:0] m_axi_araddr,
    output wire        m_axi_arvalid,
    input  wire        m_axi_arready,
    input  wire [31:0] m_axi_rdata,
    input  wire [1:0]  m_axi_rresp,
    input  wire        m_axi_rvalid,
    output wire        m_axi_rready,

    output reg         done,
    output reg         error
);
    // Register offsets (PG308 / xi2s{tx,rx}_hw.h)
    localparam [7:0] REG_CTRL   = 8'h08;  // bit0 = enable
    localparam [7:0] REG_TIMING = 8'h20;  // SCLK out divider
    localparam [7:0] REG_CH01   = 8'h30;  // channel 0/1 mux: 1 = stream/I2S channels 0,1

    localparam integer NUM_WRITES = 6;

    function [31:0] init_addr(input [2:0] i);
        case (i)
            3'd0: init_addr = RX_BASE + REG_TIMING;
            3'd1: init_addr = RX_BASE + REG_CH01;
            3'd2: init_addr = RX_BASE + REG_CTRL;
            3'd3: init_addr = TX_BASE + REG_TIMING;
            3'd4: init_addr = TX_BASE + REG_CH01;
            default: init_addr = TX_BASE + REG_CTRL;
        endcase
    endfunction

    function [31:0] init_data(input [2:0] i);
        case (i)
            3'd0, 3'd3: init_data = {28'd0, SCLK_DIV};
            default:    init_data = 32'd1;
        endcase
    endfunction

    assign m_axi_wstrb   = 4'hF;
    assign m_axi_araddr  = 32'd0;
    assign m_axi_arvalid = 1'b0;
    assign m_axi_rready  = 1'b0;

    localparam [1:0] S_ISSUE = 2'd0, S_WAIT = 2'd1, S_RESP = 2'd2, S_DONE = 2'd3;
    reg [1:0] state;
    reg [2:0] idx;

    always @(posedge aclk) begin
        if (!aresetn) begin
            state         <= S_ISSUE;
            idx           <= 3'd0;
            m_axi_awaddr  <= 32'd0;
            m_axi_awvalid <= 1'b0;
            m_axi_wdata   <= 32'd0;
            m_axi_wvalid  <= 1'b0;
            m_axi_bready  <= 1'b0;
            done          <= 1'b0;
            error         <= 1'b0;
        end else begin
            case (state)
                S_ISSUE: begin
                    m_axi_awaddr  <= init_addr(idx);
                    m_axi_wdata   <= init_data(idx);
                    m_axi_awvalid <= 1'b1;
                    m_axi_wvalid  <= 1'b1;
                    state         <= S_WAIT;
                end
                S_WAIT: begin
                    if (m_axi_awvalid && m_axi_awready) m_axi_awvalid <= 1'b0;
                    if (m_axi_wvalid  && m_axi_wready)  m_axi_wvalid  <= 1'b0;
                    if ((!m_axi_awvalid || m_axi_awready) && (!m_axi_wvalid || m_axi_wready)) begin
                        m_axi_bready <= 1'b1;
                        state        <= S_RESP;
                    end
                end
                S_RESP: begin
                    if (m_axi_bvalid) begin
                        m_axi_bready <= 1'b0;
                        if (m_axi_bresp != 2'b00) error <= 1'b1;
                        if (idx == NUM_WRITES - 1) begin
                            state <= S_DONE;
                        end else begin
                            idx   <= idx + 3'd1;
                            state <= S_ISSUE;
                        end
                    end
                end
                default: done <= 1'b1;
            endcase
        end
    end
endmodule
