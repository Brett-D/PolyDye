// Host unit tests for the klipperlink core.
#include <stdio.h>

#include "harness.h"

// Before the first kl_init(): kl_port()/kl_app() are NULL and nothing the host does can crash or write.
static void test_before_init(void)
{
    CHECK(kl_port() == NULL);
    CHECK(kl_app() == NULL);
    CHECK(!kl_is_shutdown());
    CHECK_EQ(kl_shutdown_reason(), 0);
    CHECK(!kl_host_seen());
    CHECK(!kl_is_configured());
    kl_sendf(KL_RSP_STARTING);
    kl_poll();
    kl_host_closed();
    feed_hex("06 10 15 3D 57 7E");
    CHECK_EQ(out_count(), 0);
}

int main(void)
{
    RUN(test_before_init);
    codec_tests();
    framing_tests();
    dispatch_tests();
    timing_tests();
    printf("\n%ld tests, %ld failed; %ld checks, %ld failed\n", tests_run(), tests_failed(), g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
