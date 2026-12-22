// A memory with one clock, one port that writes and one that reads; the
// read takes a clock and, with `rd_en` low, keeps the word it had. In the
// FPGA this is block RAM. Reading an address in the clock in which it is
// written may give the old word, the new one or neither: do not use it.
// (The simulation gives the old one with every bit turned over.)
module ram_sync #(
    parameter int unsigned WIDTH = 16,
    parameter int unsigned DEPTH = 1024,

    localparam int unsigned AW = $clog2(DEPTH)
) (
    input  logic             clk,

    input  logic             wr_en,
    input  logic [AW-1:0]    wr_addr,
    input  logic [WIDTH-1:0] wr_data,

    input  logic             rd_en,
    input  logic [AW-1:0]    rd_addr,
    output logic [WIDTH-1:0] rd_data
);
    // no_rw_check tells the synthesis tool the same. Without it the tool adds
    // registers, a comparator and a cell behind every output bit, to give the
    // word being written: that cell was on the design's worst path
    // (docs/hist/2026-12-22-blender-memory.md).
    (* no_rw_check *)
    logic [WIDTH-1:0] mem [DEPTH];

    always_ff @(posedge clk) begin
        if (wr_en) mem[wr_addr] <= wr_data;
`ifdef VERILATOR
        if (rd_en) rd_data <= (wr_en && wr_addr == rd_addr) ? ~mem[rd_addr] : mem[rd_addr];
`else
        if (rd_en) rd_data <= mem[rd_addr];
`endif
    end
endmodule
