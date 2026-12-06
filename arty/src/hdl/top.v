`timescale 1ns / 1ps
// Arty A7 + Pmod I2S2 (on JA) with the DiffVox effects chain (currently the 6-band PEQ).
//   audio_bd: clk_wiz (100 MHz AXI clock, 11.2896 MHz MCLK), Xilinx I2S receiver and transmitter,
//             both I2S masters, 24-bit samples in 32-bit slots (Fs = 44.1 kHz). Their AXI4-Stream
//             ports come out of the BD: i2s_rx -> diffvox_axis -> i2s_tx, all on axi_clk.
//   diffvox_axis: (L+R)/2 into diffvox_core, its stereo result back out; sw0 = bypass (dry L/R).
//   diffvox_core: PEQ with coefficients loaded over the USB-UART (921600 8N1) by
//                 sw/diffvox/diffvox_pack.py, answered with ACK 0x06 / NAK 0x15.
//   axil_init: configures and enables both I2S cores over AXI4-Lite after reset.
// The Pmod I2S2 A/D jumper must be in the SLV position (the FPGA drives the ADC clocks).
// LEDs: [0] MMCM locked, [1] I2S config done, [2] config error, [3] ~1.35 Hz blink from TX LRCLK.
// RGB:  LD0 green toggles on each good coefficient frame, LD1 blue = bypass on (both dimmed).
module top #(
    // Injected by fpga.py at synthesis time (defaults used in simulation).
    parameter [31:0] BUILD_GIT_HASH  = 32'h0,
    parameter        BUILD_GIT_DIRTY = 1'b0,
    parameter [31:0] BUILD_TIMESTAMP = 32'h0,
    // axi_clk clocks per UART bit: 100 MHz / 108 = 925.9 kBd, 0.5% off 921600.
    parameter integer UART_CLKS_PER_BIT = 108
) (
    input  wire       CLK100MHZ,
    input  wire       ck_rst,     // active-low reset button
    output wire [3:0] led,
    output wire       led0_g,     // RGB LD0 green: toggles per good coefficient frame
    output wire       led1_b,     // RGB LD1 blue: bypass
    input  wire       sw0,        // effects bypass
    // USB-UART (FT2232 channel B) to the Raspberry Pi
    input  wire       uart_txd_in,
    output wire       uart_rxd_out,

    // Pmod I2S2, top row: D/A (CS4344)
    output wire       tx_mclk,
    output wire       tx_lrck,
    output wire       tx_sclk,
    output wire       tx_data,
    // Pmod I2S2, bottom row: A/D (CS5343)
    output wire       rx_mclk,
    output wire       rx_lrck,
    output wire       rx_sclk,
    input  wire       rx_data
);
    wire axi_clk, axi_aresetn, mclk, locked;
    wire init_done, init_error;

    wire [31:0] awaddr, wdata, araddr, rdata;
    wire [3:0]  wstrb;
    wire [1:0]  bresp, rresp;
    wire awvalid, awready, wvalid, wready, bvalid, bready;
    wire arvalid, arready, rvalid, rready;
    // Audio streams (axi_clk domain): i2s_rx -> diffvox_axis -> i2s_tx
    wire [31:0] rx_axis_tdata, tx_axis_tdata;
    wire [2:0]  rx_axis_tid, tx_axis_tid;
    wire        rx_axis_tvalid, rx_axis_tready, tx_axis_tvalid, tx_axis_tready;

    audio_bd_wrapper u_bd (
        .sys_clk              (CLK100MHZ),
        .ext_reset_n          (ck_rst),
        .axi_clk              (axi_clk),
        .axi_aresetn          (axi_aresetn),
        .mclk                 (mclk),
        .locked               (locked),
        .S_AXI_CTRL_awaddr    (awaddr),
        .S_AXI_CTRL_awvalid   (awvalid),
        .S_AXI_CTRL_awready   (awready),
        .S_AXI_CTRL_wdata     (wdata),
        .S_AXI_CTRL_wstrb     (wstrb),
        .S_AXI_CTRL_wvalid    (wvalid),
        .S_AXI_CTRL_wready    (wready),
        .S_AXI_CTRL_bresp     (bresp),
        .S_AXI_CTRL_bvalid    (bvalid),
        .S_AXI_CTRL_bready    (bready),
        .S_AXI_CTRL_araddr    (araddr),
        .S_AXI_CTRL_arvalid   (arvalid),
        .S_AXI_CTRL_arready   (arready),
        .S_AXI_CTRL_rdata     (rdata),
        .S_AXI_CTRL_rresp     (rresp),
        .S_AXI_CTRL_rvalid    (rvalid),
        .S_AXI_CTRL_rready    (rready),
        .M_AXIS_RX_tdata      (rx_axis_tdata),
        .M_AXIS_RX_tid        (rx_axis_tid),
        .M_AXIS_RX_tvalid     (rx_axis_tvalid),
        .M_AXIS_RX_tready     (rx_axis_tready),
        .S_AXIS_TX_tdata      (tx_axis_tdata),
        .S_AXIS_TX_tid        (tx_axis_tid),
        .S_AXIS_TX_tvalid     (tx_axis_tvalid),
        .S_AXIS_TX_tready     (tx_axis_tready),
        .tx_lrclk             (tx_lrck),
        .tx_sclk              (tx_sclk),
        .tx_sdata             (tx_data),
        .rx_lrclk             (rx_lrck),
        .rx_sclk              (rx_sclk),
        .rx_sdata             (rx_data),
        .tx_irq               (),
        .rx_irq               ()
    );

    axil_init u_init (
        .aclk          (axi_clk),
        .aresetn       (axi_aresetn),
        .m_axi_awaddr  (awaddr),
        .m_axi_awvalid (awvalid),
        .m_axi_awready (awready),
        .m_axi_wdata   (wdata),
        .m_axi_wstrb   (wstrb),
        .m_axi_wvalid  (wvalid),
        .m_axi_wready  (wready),
        .m_axi_bresp   (bresp),
        .m_axi_bvalid  (bvalid),
        .m_axi_bready  (bready),
        .m_axi_araddr  (araddr),
        .m_axi_arvalid (arvalid),
        .m_axi_arready (arready),
        .m_axi_rdata   (rdata),
        .m_axi_rresp   (rresp),
        .m_axi_rvalid  (rvalid),
        .m_axi_rready  (rready),
        .done          (init_done),
        .error         (init_error)
    );

    // ------------------------------------------------------------------ DiffVox effects
    wire               fx_rst = ~axi_aresetn;   // proc_sys_reset output, already synchronous to axi_clk
    wire               fx_tick, fx_valid;
    wire signed [23:0] fx_in, fx_out_l, fx_out_r;
    wire [15:0]        frames_ok;

    diffvox_axis u_fx_axis (
        .clk           (axi_clk),
        .rst           (fx_rst),
        .bypass_in     (sw0),
        .s_axis_tdata  (rx_axis_tdata),
        .s_axis_tid    (rx_axis_tid),
        .s_axis_tvalid (rx_axis_tvalid),
        .s_axis_tready (rx_axis_tready),
        .m_axis_tdata  (tx_axis_tdata),
        .m_axis_tid    (tx_axis_tid),
        .m_axis_tvalid (tx_axis_tvalid),
        .m_axis_tready (tx_axis_tready),
        .sample_tick   (fx_tick),
        .audio_in      (fx_in),
        .core_valid    (fx_valid),
        .core_out_l    (fx_out_l),
        .core_out_r    (fx_out_r)
    );

    diffvox_core #(
        .CLKS_PER_BIT (UART_CLKS_PER_BIT),
        .TIMEOUT_CLKS (100000)                  // 1 ms gap between bytes drops a partial frame
    ) u_fx_core (
        .clk         (axi_clk),
        .rst         (fx_rst),
        .uart_rx_i   (uart_txd_in),             // uart_rx has its own 2-flop synchroniser
        .uart_tx_o   (uart_rxd_out),
        .sample_tick (fx_tick),
        .audio_in    (fx_in),
        .out_valid   (fx_valid),
        .audio_out_l (fx_out_l),
        .audio_out_r (fx_out_r),
        .frames_ok   (frames_ok)
    );

    // RGB LEDs at 1/16 duty (full drive is uncomfortably bright).
    reg [3:0] rgb_pwm = 4'd0;
    always @(posedge axi_clk) rgb_pwm <= rgb_pwm + 4'd1;
    assign led0_g = frames_ok[0] & (rgb_pwm == 4'd0);
    assign led1_b = sw0 & (rgb_pwm == 4'd0);

    // Forward MCLK to both converters through ODDRs (clock-capable output path).
    ODDR #(.DDR_CLK_EDGE("SAME_EDGE"), .INIT(1'b0), .SRTYPE("SYNC")) u_tx_mclk_oddr (
        .Q(tx_mclk), .C(mclk), .CE(1'b1), .D1(1'b1), .D2(1'b0), .R(1'b0), .S(1'b0)
    );
    ODDR #(.DDR_CLK_EDGE("SAME_EDGE"), .INIT(1'b0), .SRTYPE("SYNC")) u_rx_mclk_oddr (
        .Q(rx_mclk), .C(mclk), .CE(1'b1), .D1(1'b1), .D2(1'b0), .R(1'b0), .S(1'b0)
    );

    // LRCLK heartbeat: 44.1 kHz / 2^15 -> ~1.35 Hz blink. tx_lrck is generated in the MCLK domain.
    reg        lrck_d = 1'b0;
    reg [14:0] lrck_cnt = 15'd0;
    always @(posedge mclk) begin
        lrck_d <= tx_lrck;
        if (tx_lrck && !lrck_d) lrck_cnt <= lrck_cnt + 15'd1;
    end

    assign led = {lrck_cnt[14], init_error, init_done, locked};
endmodule
