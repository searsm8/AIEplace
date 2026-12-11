// Host control for the V80 bandwidth pilot: an AXI-Lite register file on Coyote's 64-bit axi_ctrl,
// plus the start/done handshake of the N_CARD_AXI hbm_channel HLS cores and a cycle timer. Coyote's
// axi_ctrl is 64 bits wide and HLS s_axilite only 32, so the cores take plain wires and this block
// owns the registers. AXI-Lite handshake follows Coyote's examples/07_perf_fpga parser. Meow.
//
// Register map (64-bit words; host setCSR/getCSR index):
//   0 W  start: any write launches every channel in read_mask | write_mask
//   1 W  read_mask      2 W write_mask
//   3 W  beats per enabled channel and direction
//   4 W  chunk_beats: write tlast period, one host LOCAL_WRITE request each
//   5 R  done mask      6 R cycles from start until every enabled channel is done
//   8+i R read checksum of channel i
// Meow.

import lynxTypes::*;

module bw_ctrl (
    input  logic                         aclk,
    input  logic                         aresetn,
    AXI4L.s                              axi_ctrl,

    output logic [N_CARD_AXI-1:0]        ch_start,
    input  logic [N_CARD_AXI-1:0]        ch_ready,
    input  logic [N_CARD_AXI-1:0]        ch_done,
    input  logic [N_CARD_AXI-1:0][31:0]  ch_checksum,
    input  logic [N_CARD_AXI-1:0]        ch_checksum_vld,
    output logic [N_CARD_AXI-1:0][31:0]  ch_read_beats,
    output logic [N_CARD_AXI-1:0][31:0]  ch_write_beats,
    output logic [31:0]                  chunk_beats
);

localparam integer N_REGS = 8 + N_CARD_AXI;
localparam integer ADDR_LSB = $clog2(AXIL_DATA_BITS/8);
localparam integer ADDR_MSB = $clog2(N_REGS);

localparam integer START_REG = 0;
localparam integer READ_MASK_REG = 1;
localparam integer WRITE_MASK_REG = 2;
localparam integer BEATS_REG = 3;
localparam integer CHUNK_REG = 4;
localparam integer DONE_REG = 5;
localparam integer TIMER_REG = 6;
localparam integer CHECKSUM_REG = 8;

logic [N_CARD_AXI-1:0] read_mask, write_mask, active_mask, done_mask, start_pending;
logic [31:0] beats;
logic [63:0] timer;
logic timer_running;
logic [N_CARD_AXI-1:0][31:0] checksum_reg;
logic start_pulse;

// AXI-Lite write channel
logic [ADDR_MSB+ADDR_LSB-1:0] awaddr_reg, araddr_reg;
logic awready_reg, wready_reg, bvalid_reg, arready_reg, rvalid_reg, aw_en;
logic [AXIL_DATA_BITS-1:0] rdata_reg;
wire write_fire = wready_reg && axi_ctrl.wvalid && awready_reg && axi_ctrl.awvalid;

always_ff @(posedge aclk) begin
    if (!aresetn) begin
        awready_reg <= 0; wready_reg <= 0; bvalid_reg <= 0; aw_en <= 1; awaddr_reg <= 0;
    end else begin
        awready_reg <= ~awready_reg && axi_ctrl.awvalid && axi_ctrl.wvalid && aw_en;
        wready_reg  <= ~wready_reg && axi_ctrl.awvalid && axi_ctrl.wvalid && aw_en;
        if (~awready_reg && axi_ctrl.awvalid && axi_ctrl.wvalid && aw_en) begin
            awaddr_reg <= axi_ctrl.awaddr;
            aw_en <= 0;
        end else if (axi_ctrl.bready && bvalid_reg) begin
            aw_en <= 1;
        end
        if (write_fire && ~bvalid_reg) bvalid_reg <= 1;
        else if (axi_ctrl.bready && bvalid_reg) bvalid_reg <= 0;
    end
end

always_ff @(posedge aclk) begin
    if (!aresetn) begin
        read_mask <= 0; write_mask <= 0; beats <= 0; chunk_beats <= 32'd1; start_pulse <= 0;
    end else begin
        start_pulse <= 0;
        if (write_fire) begin
            case (awaddr_reg[ADDR_LSB+:ADDR_MSB])
                START_REG:      start_pulse <= 1;
                READ_MASK_REG:  read_mask <= axi_ctrl.wdata[N_CARD_AXI-1:0];
                WRITE_MASK_REG: write_mask <= axi_ctrl.wdata[N_CARD_AXI-1:0];
                BEATS_REG:      beats <= axi_ctrl.wdata[31:0];
                CHUNK_REG:      chunk_beats <= axi_ctrl.wdata[31:0];
                default: ;
            endcase
        end
    end
end

// AXI-Lite read channel
always_ff @(posedge aclk) begin
    if (!aresetn) begin
        arready_reg <= 0; rvalid_reg <= 0; araddr_reg <= 0; rdata_reg <= 0;
    end else begin
        if (~arready_reg && axi_ctrl.arvalid) begin
            arready_reg <= 1;
            araddr_reg <= axi_ctrl.araddr;
        end else begin
            arready_reg <= 0;
        end
        if (arready_reg && axi_ctrl.arvalid && ~rvalid_reg) begin
            rvalid_reg <= 1;
            rdata_reg <= 0;
            if (araddr_reg[ADDR_LSB+:ADDR_MSB] == DONE_REG)
                rdata_reg[N_CARD_AXI-1:0] <= done_mask;
            else if (araddr_reg[ADDR_LSB+:ADDR_MSB] == TIMER_REG)
                rdata_reg <= timer;
            else if (araddr_reg[ADDR_LSB+:ADDR_MSB] >= CHECKSUM_REG &&
                     araddr_reg[ADDR_LSB+:ADDR_MSB] < CHECKSUM_REG + N_CARD_AXI)
                rdata_reg[31:0] <= checksum_reg[araddr_reg[ADDR_LSB+:ADDR_MSB] - CHECKSUM_REG];
        end else if (rvalid_reg && axi_ctrl.rready) begin
            rvalid_reg <= 0;
        end
    end
end

assign axi_ctrl.awready = awready_reg;
assign axi_ctrl.wready  = wready_reg;
assign axi_ctrl.bvalid  = bvalid_reg;
assign axi_ctrl.bresp   = 2'b0;
assign axi_ctrl.arready = arready_reg;
assign axi_ctrl.rvalid  = rvalid_reg;
assign axi_ctrl.rdata   = rdata_reg;
assign axi_ctrl.rresp   = 2'b0;

// Channel handshake: ap_start holds until the core takes it (ap_ready); ap_done latches. Meow.
assign active_mask = read_mask | write_mask;

// Data registers (checksums, timer) take no reset: on the V80 the shell's reset fanout was this
// block's worst path. Meow.
always_ff @(posedge aclk) begin
    for (int i = 0; i < N_CARD_AXI; i++)
        if (ch_checksum_vld[i]) checksum_reg[i] <= ch_checksum[i];
end

always_ff @(posedge aclk) begin
    if (!aresetn) begin
        start_pending <= 0; done_mask <= 0; timer_running <= 0;
    end else begin
        for (int i = 0; i < N_CARD_AXI; i++) begin
            if (start_pulse) begin
                start_pending[i] <= active_mask[i];
                done_mask[i] <= ~active_mask[i];
            end else begin
                if (ch_ready[i]) start_pending[i] <= 0;
                if (ch_done[i]) done_mask[i] <= 1;
            end
        end
        if (start_pulse) begin
            timer <= 0;
            timer_running <= 1;
        end else if (timer_running) begin
            if (&done_mask) timer_running <= 0;
            else timer <= timer + 1;
        end
    end
end

always_comb begin
    ch_start = start_pending;
    for (int i = 0; i < N_CARD_AXI; i++) begin
        ch_read_beats[i]  = read_mask[i]  ? beats : 32'd0;
        ch_write_beats[i] = write_mask[i] ? beats : 32'd0;
    end
end

endmodule
