/* Exercise the same decoder and repeater receive interrupt that drive the physical status light. */
#include <assert.h>
#include <stdio.h>
#include "../dongle-fw/src/link.c"

static const uint8_t imu[18] = { 'p' }, lh1[9] = { 'q' }, lh2[] = { 's', 1, 2 };
static const uint8_t battery[] = { 'B', 80 }, drops[5] = { 'D' };

static void tick(unsigned ms)
{
  while (ms--) { ms_ticks++; link_tick_ms(); }
}

static int append_frame(uint8_t *resp, int pos, const uint8_t *frame, int len)
{
  assert(len > 0 && pos + 1 + len <= DML_MAXLEN);
  resp[pos++] = (uint8_t)len;
  memcpy(resp + pos, frame, (size_t)len);
  return pos + len;
}

static void main_hears(int slot, const uint8_t *frame, int len, int relayed)
{
  slot_t *s = &sl[slot];
  uint8_t buf[DML_MAXLEN + 1] = { 0, DML_RESP, (uint8_t)slot };
  buf[3] = (s->last_seq + 1) & DML_F_SEQ_MASK;
  const int n = len ? append_frame(buf + 1, DML_RESP_HDR, frame, len) : DML_RESP_HDR;
  buf[0] = (uint8_t)n;
  if (relayed) answer_take(s, (uint8_t)slot, buf + 1, n, 0, 0);
  else assert(poll_end(s, (uint8_t)slot, buf, n, -1));
  while (decode_step(s)) {}
}

/* A full 8- or 32-frame batch. Start with battery reports so looking only at the first tag fails. */
static int make_batch(uint8_t *out, int wide, int with_tracking)
{
  dmb_t batch;
  dmc_state_t codec;
  dmp_state_t light;
  dmc_reset(&codec);
  dmp_reset(&light);
  dmb_begin_w(&batch, out, DML_MAXLEN - DML_RESP_HDR - 1, wide);
  for (int i = 1; i < batch.max; i++) dmb_add_raw(&batch, battery, sizeof battery);
  if (!with_tracking) dmb_add_raw(&batch, battery, sizeof battery);
  else if (wide) dmb_add_raw(&batch, imu, sizeof imu);
  else assert(dmb_add(&batch, &codec, &light, lh1, sizeof lh1));
  const int n = dmb_end(&batch, 1);
  assert(n > 0);
  return n;
}

static void test_main(void)
{
  ms_ticks = UINT32_MAX - 100;
  tick(4999);
  assert(link_led_awake());
  tick(1);
  assert(!link_led_awake());
  assert(link_led() == -1);
  slot_reset(0);
  main_hears(0, NULL, 0, 0);
  main_hears(0, drops, sizeof drops, 0);
  main_hears(0, battery, sizeof battery, 0);
  main_hears(0, imu, sizeof imu - 1, 0);
  main_hears(0, lh1, 1, 0);
  assert(!link_led_awake());

  sl[0].up_tail = UPQ - 2;   /* USB backpressure: receiving a sample still wakes the light */
  main_hears(0, imu, sizeof imu, 0);
  assert(link_led_awake() && sl[0].drops);
  tick(59999);
  slot_reset(1);
  main_hears(1, lh2, sizeof lh2, 1);
  tick(59999);
  assert(link_led_awake());
  tick(1);
  assert(!link_led_awake());
  ms_ticks = UINT32_MAX;
  tick(2);
  assert(!link_led_awake());

  uint8_t batch[DML_MAXLEN];
  for (int wide = 0; wide <= 1; wide++) {
    sl[1].batch = wide + 1;
    sl[1].check = 1;
    slot_reset(1);
    int n = make_batch(batch, wide, 0);
    main_hears(1, batch, n, 0);
    assert(!link_led_awake());
    n = make_batch(batch, wide, 1);
    batch[n - 1] ^= 0x80;
    main_hears(1, batch, n, 0);
    assert(!link_led_awake());
    slot_reset(1);
    batch[n - 1] ^= 0x80;
    main_hears(1, batch, n, 1);
    assert(link_led_awake());
    tick(60000);
  }
}

static int pair_for(uint8_t seconds, uint8_t slot_plus_one)
{
  const uint8_t cmd[64] = { 0x24, 0, seconds, slot_plus_one };
  uint8_t reply[61], status = 0;
  assert(link_cmd(cmd, reply, &status));
  return status;
}

static uint8_t pairing_flags(void)
{
  const uint8_t cmd[64] = { 0x25 };
  uint8_t reply[61], status = 0;
  assert(link_cmd(cmd, reply, &status) && status == 0);
  return reply[60];
}

static void test_pairing(void)
{
  /* A targeted window whose deadline lands exactly at uptime zero. Polling the manager does not extend it. */
  ms_ticks = UINT32_MAX - 999;
  assert(!link_led_awake() && !pairing_flags());
  assert(pair_for(1, 4) == 0 && pairing_flags() == (1 | (4 << 1)));
  tick(999);
  assert(link_led_awake() && pairing_flags());
  tick(1);
  assert(!link_led_awake() && !pairing_flags());

  /* The longest accepted window outlasts the tracking timer. Cancelling or replacing it takes effect at once. */
  assert(pair_for(255, 0) == 0);
  tick(254999);
  assert(link_led_awake());
  tick(1);
  assert(!link_led_awake());
  assert(pair_for(30, 0) == 0 && link_led_awake());
  assert(pair_for(1, 0) == 0);
  tick(1000);
  assert(!link_led_awake());
  assert(pair_for(30, 0) == 0 && link_led_awake());
  assert(pair_for(0, 0) == 0 && !link_led_awake());

  /* Re-pair an existing slot through the real join handler. Assignment beacons can continue after success. */
  const uint8_t request[DML_JREQ_LEN] = { DML_JREQ, 1, 2, 3, 4, 5, 6, 7, 8, DML_JF_PAIR };
  pairs.used = 1u << 3;
  memcpy(pairs.id[3], request + 1, 8);
  assert(pair_for(30, 4) == 0 && link_led_awake());
  join_request(request);
  assert(just_paired_slot == 3 && assign_left && !pairing_flags() && !link_led_awake());

  /* A sample received during pairing keeps its original 60 seconds after the window closes. */
  assert(pair_for(30, 4) == 0);
  main_hears(3, imu, sizeof imu, 0);
  tick(1000);
  assert(pair_for(0, 0) == 0 && !pairing_flags());
  tick(58999);
  assert(link_led_awake());
  tick(1);
  assert(!link_led_awake());
  pairs.r.role = 1;
  assert(pair_for(30, 0) == 2 && !pairing_flags() && !link_led_awake());
  pairs.r.role = 0;
}

static void check_role_light(int role, int awake)
{
  const uint8_t cmd[64] = { 0x3D };
  uint8_t reply[61], status = 0;
  assert(link_cmd(cmd, reply, &status) && status == 0);
  assert(reply[30] == (uint8_t)role && link_led() == role && link_led_awake() == awake);
}

static void test_role_lights(void)
{
  for (int awake = 0; awake <= 1; awake++) {
    role_run = 0;
    if (awake) main_hears(3, imu, sizeof imu, 0);
    check_role_light(-1, awake);                 /* main, including without a USB host */
    role_run = 1; sv_mbase = 0;
    check_role_light(0, awake);                  /* searching */
    sv_mbase = 1; sv_search = 0; sv_mrssi16 = (SAT_WEAK_DBM - 1) * 16;
    sv_need_ms = ms_ticks - 300;
    check_role_light(1, awake);                  /* standby */
    sv_need_ms = ms_ticks;
    check_role_light(2, awake);                  /* relaying */
    sv_mrssi16 = SAT_WEAK_DBM * 16;
    check_role_light(3, awake);                  /* weak signal */
  }
  tick(60000);
  check_role_light(3, 0);
}

static void repeater_hears(const uint8_t *p, int n, int crc_ok)
{
  uint8_t *b = sr_buf[sr_cur];
  b[0] = (uint8_t)n;
  memcpy(b + 1, p, (size_t)n);
  stub_timer2.CC[0]++;
  stub_radio.RXMATCH = 1;
  stub_radio.CRCSTATUS = (uint32_t)crc_ok;
  stub_radio.EVENTS_END = 1;
  RADIO_IRQHandler();
}

static void test_repeater(void)
{
  role_run = 1; sv_mbase = 1; sp_phase = SP_RX;
  sv_mrssi16 = (SAT_WEAK_DBM + 1) * 16;
  uint8_t resp[DML_MAXLEN] = { DML_RESP, 0 };
  repeater_hears(resp, DML_RESP_HDR, 1);
  int pos = append_frame(resp, DML_RESP_HDR, drops, sizeof drops);
  pos = append_frame(resp, pos, battery, sizeof battery);
  repeater_hears(resp, pos, 1);
  assert(!link_led_awake() && link_led() == 3);   /* weak signal stays visible to the host */
  const uint8_t poll[DML_POLL_HDR] = { DML_POLL, 0 };
  repeater_hears(poll, sizeof poll, 1);
  int n = append_frame(resp, pos, lh2, sizeof lh2);
  resp[1] = DML_SLOTS;
  repeater_hears(resp, n, 1);
  resp[1] = 0;
  repeater_hears(resp, n, 0);
  repeater_hears(resp, n - 1, 1);                 /* truncated length entry */
  assert(!link_led_awake());
  repeater_hears(resp, n, 1);
  assert(link_led_awake());
  tick(60000);

  uint8_t frame[DML_MAXLEN];
  dmc_state_t codec;
  dmc_reset(&codec);
  const int compressed = dmc_encode(&codec, lh1, sizeof lh1, frame);
  assert(compressed > 0 && frame[0] == DMC_LH1);
  n = append_frame(resp, pos, frame, compressed);
  repeater_hears(resp, n, 1);
  assert(link_led_awake());
  tick(60000);

  /* The first packet is still in the mailbox when the second one arrives. Neither ordering may
     lose the only tracking sample or extend its window to the time the main loop reads it. */
  repeater_hears(resp, pos, 1);
  repeater_hears(resp, n, 1);
  tick(59999);
  assert(link_led_awake());
  tick(1);
  assert(!link_led_awake());
  repeater_hears(resp, n, 1);
  tick(1000);
  repeater_hears(resp, n, 1);
  tick(59000);
  assert(link_led_awake());
  tick(1000);
  assert(!link_led_awake());
  repeater_hears(resp, n, 1);
  tick(60000);
  assert(!link_led_awake());

  for (int wide = 0; wide <= 1; wide++) {
    n = append_frame(resp, pos, frame, make_batch(frame, wide, 0));
    repeater_hears(resp, n, 1);
    assert(!link_led_awake());
    n = append_frame(resp, pos, frame, make_batch(frame, wide, 1));
    repeater_hears(resp, n, 1);
    assert(link_led_awake());
    tick(60000);
  }
}

int main(void)
{
  test_main();
  test_pairing();
  test_role_lights();
  test_repeater();
  puts("led_test: boot, idle timeout, pairing, all roles, decoded and repeated tracking passed");
  return 0;
}
