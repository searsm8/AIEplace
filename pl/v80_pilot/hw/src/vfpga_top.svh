// V80 bandwidth pilot vFPGA: one hbm_channel HLS core per Coyote card stream, all under bw_ctrl.
// Included by Coyote's generated design_user_logic module, so the shell interfaces are in scope. Meow.

logic [N_CARD_AXI-1:0]       ch_start, ch_ready, ch_done, ch_checksum_vld;
logic [N_CARD_AXI-1:0][31:0] ch_checksum, ch_read_beats, ch_write_beats;
logic [31:0]                 chunk_beats;

bw_ctrl inst_bw_ctrl (
    .aclk(aclk), .aresetn(aresetn), .axi_ctrl(axi_ctrl),
    .ch_start(ch_start), .ch_ready(ch_ready), .ch_done(ch_done),
    .ch_checksum(ch_checksum), .ch_checksum_vld(ch_checksum_vld),
    .ch_read_beats(ch_read_beats), .ch_write_beats(ch_write_beats), .chunk_beats(chunk_beats)
);

for (genvar i = 0; i < N_CARD_AXI; i++) begin : gen_channel
    hbm_channel_hls_ip inst_channel (
        .s_card_in_TDATA   (axis_card_recv[i].tdata),
        .s_card_in_TKEEP   (axis_card_recv[i].tkeep),
        .s_card_in_TSTRB   (0),
        .s_card_in_TLAST   (axis_card_recv[i].tlast),
        .s_card_in_TVALID  (axis_card_recv[i].tvalid),
        .s_card_in_TREADY  (axis_card_recv[i].tready),

        .m_card_out_TDATA  (axis_card_send[i].tdata),
        .m_card_out_TKEEP  (axis_card_send[i].tkeep),
        .m_card_out_TSTRB  (),
        .m_card_out_TLAST  (axis_card_send[i].tlast),
        .m_card_out_TVALID (axis_card_send[i].tvalid),
        .m_card_out_TREADY (axis_card_send[i].tready),

        .read_beats        (ch_read_beats[i]),
        .write_beats       (ch_write_beats[i]),
        .chunk_beats       (chunk_beats),
        .port_r            (8'(i)),  // HLS renames the C argument `port` to port_r. Meow.
        .checksum          (ch_checksum[i]),
        .checksum_ap_vld   (ch_checksum_vld[i]),

        .ap_start          (ch_start[i]),
        .ap_ready          (ch_ready[i]),
        .ap_done           (ch_done[i]),
        .ap_idle           (),
        .ap_clk            (aclk),
        .ap_rst_n          (aresetn)
    );
    always_comb axis_card_send[i].tid = 0;
end

always_comb sq_rd.tie_off_m();
always_comb sq_wr.tie_off_m();
always_comb cq_rd.tie_off_s();
always_comb cq_wr.tie_off_s();
always_comb notify.tie_off_m();
