// Block RAM with two ports: the first writes a word or reads one, the second
// reads. Both answer a clock after the address. For a memory that is filled while
// nobody reads, and then read at two places in every clock.
//
// While `a_we` is high the first port's address is where to write, and `a_q` is anything. The second port must
// not read the word that is being written.
module ram_write_or_read #(
    parameter int unsigned WIDTH = 16,
    parameter int unsigned DEPTH = 1024,

    localparam int unsigned AW = $clog2(DEPTH)
) (
    input  logic             clk,
    input  logic             a_we,
    input  logic [AW-1:0]    a_addr,
    input  logic [WIDTH-1:0] a_data,
    output logic [WIDTH-1:0] a_q,
    input  logic [AW-1:0]    b_addr,
    output logic [WIDTH-1:0] b_q
);
    (* no_rw_check *)
    logic [WIDTH-1:0] mem [DEPTH];

    always_ff @(posedge clk) begin
        if (a_we) mem[a_addr] <= a_data;
        else      a_q <= mem[a_addr];
    end
    always_ff @(posedge clk) b_q <= mem[b_addr];
endmodule
