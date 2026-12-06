-- uart_rx.vhd - 8N1 UART receiver, single clock domain.
--
-- Everything runs on clk; the bit timing comes from a counter (CLKS_PER_BIT), not from a
-- divided clock, so there's only one clock in the design. 921600 baud at 100 MHz:
-- CLKS_PER_BIT = 108 (0.5% fast, well inside UART tolerance).
-- byte_valid pulses for one clk when a byte with a good stop bit has arrived.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity uart_rx is
    generic (CLKS_PER_BIT : positive := 108);
    port (
        clk        : in  std_logic;
        rst        : in  std_logic;
        rx         : in  std_logic;                      -- the pin (asynchronous)
        byte_out   : out std_logic_vector(7 downto 0);
        byte_valid : out std_logic
    );
end entity;

architecture rtl of uart_rx is
    type state_t is (IDLE, START, DATA, STOP);
    signal state   : state_t := IDLE;
    signal rx_sync : std_logic_vector(1 downto 0) := "11"; -- 2-flop synchroniser
    signal cnt     : natural range 0 to CLKS_PER_BIT - 1 := 0;
    signal bit_idx : natural range 0 to 7 := 0;
    signal shreg   : std_logic_vector(7 downto 0) := (others => '0');
begin
    process (clk)
    begin
        if rising_edge(clk) then
            rx_sync    <= rx_sync(0) & rx;
            byte_valid <= '0';
            if rst = '1' then
                state <= IDLE;
                cnt   <= 0;
            else
                case state is
                    when IDLE =>
                        if rx_sync(1) = '0' then             -- falling edge: start bit
                            state <= START;
                            cnt   <= 0;
                        end if;

                    when START =>                            -- check it's still low mid-bit
                        if cnt = CLKS_PER_BIT / 2 - 1 then
                            cnt <= 0;
                            if rx_sync(1) = '0' then
                                state   <= DATA;
                                bit_idx <= 0;
                            else
                                state <= IDLE;               -- glitch, not a start bit
                            end if;
                        else
                            cnt <= cnt + 1;
                        end if;

                    when DATA =>                             -- sample mid-bit, LSB first
                        if cnt = CLKS_PER_BIT - 1 then
                            cnt   <= 0;
                            shreg <= rx_sync(1) & shreg(7 downto 1);
                            if bit_idx = 7 then
                                state <= STOP;
                            else
                                bit_idx <= bit_idx + 1;
                            end if;
                        else
                            cnt <= cnt + 1;
                        end if;

                    when STOP =>
                        if cnt = CLKS_PER_BIT - 1 then
                            cnt   <= 0;
                            state <= IDLE;
                            if rx_sync(1) = '1' then         -- framing check
                                byte_valid <= '1';
                            end if;
                        else
                            cnt <= cnt + 1;
                        end if;
                end case;
            end if;
        end if;
    end process;

    byte_out <= shreg;
end architecture;
