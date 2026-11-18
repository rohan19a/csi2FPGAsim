// AXI4-Stream video filter: optional pixel inversion with one register stage.
//
// Matches the AXI4-Stream video convention used by the AMD MIPI CSI-2 RX
// Subsystem and other video IP:
//   tuser[0] = start of frame (first pixel of a frame)
//   tlast    = end of line   (last pixel of a line)
//
// Full throughput (one beat per clock) with correct backpressure.
// Use this as a template for real processing blocks.

`default_nettype none

module axis_video_invert #(
    parameter int DATA_W = 16   // e.g. YUV422 8-bit, 1 pixel/clock
) (
    input  wire              aclk,
    input  wire              aresetn,

    input  wire              invert_en,

    // Slave (input) stream
    input  wire [DATA_W-1:0] s_axis_tdata,
    input  wire              s_axis_tvalid,
    output wire              s_axis_tready,
    input  wire              s_axis_tuser,
    input  wire              s_axis_tlast,

    // Master (output) stream
    output reg  [DATA_W-1:0] m_axis_tdata,
    output reg               m_axis_tvalid,
    input  wire              m_axis_tready,
    output reg               m_axis_tuser,
    output reg               m_axis_tlast
);

    // Accept a new beat whenever the output register is empty or being drained.
    assign s_axis_tready = !m_axis_tvalid || m_axis_tready;

    always_ff @(posedge aclk) begin
        if (!aresetn) begin
            m_axis_tvalid <= 1'b0;
            m_axis_tdata  <= '0;
            m_axis_tuser  <= 1'b0;
            m_axis_tlast  <= 1'b0;
        end else if (s_axis_tready) begin
            m_axis_tvalid <= s_axis_tvalid;
            if (s_axis_tvalid) begin
                m_axis_tdata <= invert_en ? ~s_axis_tdata : s_axis_tdata;
                m_axis_tuser <= s_axis_tuser;
                m_axis_tlast <= s_axis_tlast;
            end
        end
    end

endmodule

`default_nettype wire
