-- diffvox_core.vhd - the DiffVox effects chain, without the audio pins.
--
-- The I2S (Pmod line in/out) wrapper drives sample_tick once per sample with audio_in,
-- and takes audio_out_l/r when out_valid pulses. Mono in, stereo out, as DiffVox.
--
-- Built so far:   UART -> coef_loader -> coef_ram -> PEQ (6 biquads)
-- To come:        COMP -> split into dry pan / ping-pong DLY / FDN -> mix (see NOTES.md)

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.coef_map_pkg.all;

entity diffvox_core is
    generic (
        CLKS_PER_BIT : positive := 108;                    -- 921600 baud at 100 MHz
        TIMEOUT_CLKS : positive := 100_000
    );
    port (
        clk         : in  std_logic;                       -- 100 MHz
        rst         : in  std_logic;
        uart_rx_i   : in  std_logic;                       -- from the Pi
        uart_tx_o   : out std_logic;                       -- ACK / NAK to the Pi
        sample_tick : in  std_logic;                       -- one clk per sample (fs)
        audio_in    : in  signed(23 downto 0);
        out_valid   : out std_logic;
        audio_out_l : out signed(23 downto 0);
        audio_out_r : out signed(23 downto 0);
        frames_ok   : out unsigned(15 downto 0)
    );
end entity;

architecture rtl of diffvox_core is
    signal rx_byte  : std_logic_vector(7 downto 0);
    signal rx_valid : std_logic;
    signal tx_start : std_logic;
    signal tx_byte  : std_logic_vector(7 downto 0);

    signal wr_en    : std_logic;
    signal wr_addr  : natural range 0 to TOTAL_WORDS - 1;
    signal wr_data  : std_logic_vector(31 downto 0);
    signal bank     : std_logic;

    signal peq_addr : natural range 0 to PEQ_WORDS - 1;
    signal peq_coef : signed(31 downto 0);
    signal peq_out  : signed(23 downto 0);
    signal peq_vld  : std_logic;
begin
    -- ---------------------------------------------------------------- coefficients in
    u_rx : entity work.uart_rx
        generic map (CLKS_PER_BIT => CLKS_PER_BIT)
        port map (clk => clk, rst => rst, rx => uart_rx_i, byte_out => rx_byte, byte_valid => rx_valid);

    u_tx : entity work.uart_tx
        generic map (CLKS_PER_BIT => CLKS_PER_BIT)
        port map (clk => clk, rst => rst, start => tx_start, byte_in => tx_byte, tx => uart_tx_o, busy => open);

    u_loader : entity work.coef_loader
        generic map (TIMEOUT_CLKS => TIMEOUT_CLKS)
        port map (
            clk => clk, rst => rst, rx_byte => rx_byte, rx_valid => rx_valid,
            sample_tick => sample_tick,
            wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data, active_bank => bank,
            tx_start => tx_start, tx_byte => tx_byte, frames_ok => frames_ok);

    -- ---------------------------------------------------------------- PEQ
    u_peq_coefs : entity work.coef_ram
        generic map (BASE => PEQ_BASE, NWORDS => PEQ_WORDS, INIT_BIQUADS => true)
        port map (
            clk => clk, wr_en => wr_en, wr_addr => wr_addr, wr_data => wr_data,
            active_bank => bank, rd_addr => peq_addr, rd_data => peq_coef);

    u_peq : entity work.biquad_cascade
        generic map (N_STAGES => 6, FRAC => COEF_FRAC)
        port map (
            clk => clk, rst => rst, in_valid => sample_tick, x_in => audio_in,
            out_valid => peq_vld, y_out => peq_out, rd_addr => peq_addr, rd_data => peq_coef);

    -- ---------------------------------------------------------------- out (for now: PEQ only)
    audio_out_l <= peq_out;
    audio_out_r <= peq_out;
    out_valid   <= peq_vld;
end architecture;
