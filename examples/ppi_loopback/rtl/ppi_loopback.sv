// PPI loopback: registers D-PHY RX PPI lane signals through a 2-stage pipeline.
// Stand-in for a real CSI-2 receiver front end; replace with your own logic.

`default_nettype none

module ppi_loopback #(
    parameter int LANES = 2
) (
    input  wire               clk,
    input  wire               rst,

    input  wire [8*LANES-1:0] rx_data,
    input  wire [LANES-1:0]   rx_valid,
    input  wire [LANES-1:0]   rx_active,
    input  wire [LANES-1:0]   rx_sync,

    output logic [8*LANES-1:0] tx_data,
    output logic [LANES-1:0]   tx_valid,
    output logic [LANES-1:0]   tx_active,
    output logic [LANES-1:0]   tx_sync
);

    logic [8*LANES-1:0] d_q;
    logic [LANES-1:0]   v_q, a_q, s_q;

    always_ff @(posedge clk) begin
        if (rst) begin
            {v_q, a_q, s_q}                = '0;
            {tx_valid, tx_active, tx_sync} = '0;
        end else begin
            {d_q, v_q, a_q, s_q}                    <= {rx_data, rx_valid, rx_active, rx_sync};
            {tx_data, tx_valid, tx_active, tx_sync} <= {d_q, v_q, a_q, s_q};
        end
    end

endmodule

`default_nettype wire
