-- uart_tx.vhd - 8N1 UART transmitter, single clock domain. Used for the ACK/NAK byte.
-- Pulse start for one clk with byte_in valid; busy is high until the stop bit is done.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity uart_tx is
    generic (CLKS_PER_BIT : positive := 108);
    port (
        clk     : in  std_logic;
        rst     : in  std_logic;
        start   : in  std_logic;
        byte_in : in  std_logic_vector(7 downto 0);
        tx      : out std_logic;
        busy    : out std_logic
    );
end entity;

architecture rtl of uart_tx is
    signal shreg   : std_logic_vector(9 downto 0) := (others => '1');  -- stop & data & start
    signal cnt     : natural range 0 to CLKS_PER_BIT - 1 := 0;
    signal bits    : natural range 0 to 10 := 0;                       -- bits still to send
begin
    process (clk)
    begin
        if rising_edge(clk) then
            if rst = '1' then
                shreg <= (others => '1');
                bits  <= 0;
            elsif bits = 0 then
                if start = '1' then
                    shreg <= '1' & byte_in & '0';
                    bits  <= 10;
                    cnt   <= 0;
                end if;
            elsif cnt = CLKS_PER_BIT - 1 then
                cnt   <= 0;
                shreg <= '1' & shreg(9 downto 1);
                bits  <= bits - 1;
            else
                cnt <= cnt + 1;
            end if;
        end if;
    end process;

    tx   <= shreg(0) when bits /= 0 else '1';
    busy <= '1' when bits /= 0 else '0';
end architecture;
