// The texture cache's words of one quarter and way: a memory of 2**AW 16-bit words in block RAM, with two reads in every
// clock, each answered three clocks after its address.
//
// It is built of 1024-word blocks, one block RAM each. A block RAM's output arrives late in the clock, and choosing among
// several takes time as well, so each block's output goes into a register of its own and the choice among those into another.
//
// The first read shares its port with the write: in a clock with `wr_en` it reads nothing of use. The cache writes only while
// nobody reads, so that costs nothing, and the second read takes no block RAM more. A read of a word in the clock it is written, or in the two
// clocks after, means nothing.
module rast_texram #(
    parameter int unsigned AW = 12,          // 2**AW words
    localparam int unsigned BW = (AW > 11) ? AW - 10 : 1       // bits of a block RAM's number; two at least
) (
    input  logic          clk,
    input  logic          wr_en,
    input  logic [AW-1:0] wr_addr,
    input  logic [15:0]   wr_data,
    input  logic [1:0][AW-1:0] rd_addr,
    output logic [1:0][15:0]   rd_data       // three clocks later
);
    logic [1:0][15:0]   block_q [2**BW];
    logic [1:0][BW-1:0] block_1, block_2;
    wire  [BW+9:0]      wr_at  = (BW + 10)'(wr_addr);
    wire  [BW+9:0]      second = (BW + 10)'(rd_addr[1]);
    wire  [BW+9:0]      first  = wr_en ? wr_at : (BW + 10)'(rd_addr[0]);

    for (genvar b = 0; b < 2**BW; b++) begin : g_block
        logic [1:0][15:0] q;
        ram_write_or_read #(.WIDTH(16), .DEPTH(1024)) u_ram (
            .clk,
            .a_we  (wr_en && wr_at[BW+9:10] == BW'(b)),
            .a_addr(first[9:0]),
            .a_data(wr_data),
            .a_q   (q[0]),
            .b_addr(second[9:0]),
            .b_q   (q[1])
        );
        always_ff @(posedge clk) block_q[b] <= q;
    end

    always_ff @(posedge clk) begin
        block_1 <= {second[BW+9:10], first[BW+9:10]};
        for (int k = 0; k < 2; k++) begin
            block_2[k] <= block_1[k];
            rd_data[k] <= block_q[block_2[k]][k];
        end
    end
endmodule
