// Stand-in for the polydye object (kl_polydye.c), which isn't part of the core: kl_polydye_reset() and every
// kl_cmd_config_polydye / kl_cmd_polydye_* handler. config_polydye checks the oid like the real object does
// (KL_STR_BAD_OID); the others only record that they ran.
#include <stdio.h>

#include "harness.h"

int stub_polydye_resets;
int stub_handler_calls;
char stub_last_handler[48];
uint32_t stub_last_args[KL_MAX_COMMAND_PARAMS];

void kl_polydye_reset(void)
{
    stub_polydye_resets++;
}

static void record(const char *name, const uint32_t *args)
{
    stub_handler_calls++;
    snprintf(stub_last_handler, sizeof(stub_last_handler), "%s", name);
    memcpy(stub_last_args, args, sizeof(stub_last_args));
}

void kl_cmd_config_polydye(const uint32_t *args)
{
    record("config_polydye", args);
    if (!kl_oid_valid((uint8_t)args[0]))
        kl_shutdown(KL_STR_BAD_OID);
}

#define STUB(name)                                                                                                  \
    void kl_cmd_##name(const uint32_t *args)                                                                        \
    {                                                                                                               \
        record(#name, args);                                                                                        \
    }

STUB(polydye_query)
STUB(polydye_query_pass)
STUB(polydye_set_mode)
STUB(polydye_set_template)
STUB(polydye_set_pulse)
STUB(polydye_query_cartridge)
STUB(polydye_set_level)
STUB(polydye_query_level)
STUB(polydye_spit)
STUB(polydye_spit_run)
STUB(polydye_set_spit_random)
STUB(polydye_set_clock)
STUB(polydye_query_clock)
STUB(polydye_schedule)
STUB(polydye_cancel)
STUB(polydye_query_run)
STUB(polydye_prewarm)
STUB(polydye_query_prewarm)
STUB(polydye_set_fire_gap)
STUB(polydye_query_fire_gap)
STUB(polydye_query_boot)
