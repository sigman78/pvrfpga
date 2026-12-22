// A memory with one clock, one port that writes and one that reads; the
// read takes a clock and, with `rd_en` low, keeps the word it had. In the
// FPGA this is block RAM. Reading an address in the clock in which it is
// written may give the old word, the new one or neither: do not use it.
// (The simulation gives the old one with every bit turned over.)
//
// The synthesis tool does not know that. It adds a bypass, which gives the word being
// written: a cell behind every output bit, and a register for the write's address,
// data and enable. With BYPASS = 0 it is told (no_rw_check), and both are gone. That is right where
// the write comes out of registers; where it does not, the tool's registers are what makes it fast enough
// (docs/hist/2026-12-22-blender-memory.md).
module ram_sync #(
    parameter int unsigned WIDTH = 16,
    parameter int unsigned DEPTH = 1024,
    /* verilator lint_off UNUSEDPARAM */
    parameter bit          BYPASS = 1'b1,       // see above (used in an attribute only, which lint does not see)
    /* verilator lint_on UNUSEDPARAM */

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
    (* no_rw_check = !BYPASS *)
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
