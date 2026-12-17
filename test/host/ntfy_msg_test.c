/* Host test for main/ntfy_msg.c: the JSON PigAlarm publishes to ntfy, topic/server checks, the
 * retry schedule and the offline queue. cc -std=c11 -I main test/host/ntfy_msg_test.c main/ntfy_msg.c */
#include <stdio.h>
#include <string.h>

#include "ntfy_msg.h"

static int fails;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            fails++;                                                    \
        }                                                               \
    } while (0)

#define CHECK_STR(got, want)                                                    \
    do {                                                                        \
        if (strcmp((got), (want)) != 0) {                                       \
            printf("FAIL %s:%d:\n  got  %s\n  want %s\n", __FILE__, __LINE__,   \
                   (got), (want));                                              \
            fails++;                                                            \
        }                                                                       \
    } while (0)

static ntfy_msg_t msg(const char *title, const char *body, const char *tags, int prio, int key, bool realert,
                      int64_t t)
{
    ntfy_msg_t m;
    memset(&m, 0, sizeof(m));
    snprintf(m.title, sizeof(m.title), "%s", title);
    snprintf(m.body, sizeof(m.body), "%s", body);
    snprintf(m.tags, sizeof(m.tags), "%s", tags);
    m.priority = (uint8_t)prio;
    m.key = (uint8_t)key;
    m.realert = realert;
    m.queued_ms = t;
    return m;
}

static void test_escape(void)
{
    char out[64];
    CHECK(ntfy_json_escape(out, sizeof(out), "a\"b\\c\nd\te\x01") == 19);
    CHECK_STR(out, "a\\\"b\\\\c\\nd\\te\\u0001");
    CHECK(ntfy_json_escape(out, sizeof(out), "12.5 \xc2\xb0" "C") == 8);   /* UTF-8 kept */
    CHECK_STR(out, "12.5 \xc2\xb0" "C");
    /* cut at a whole escape, never half of one, and the full length is reported */
    char small[4];
    CHECK(ntfy_json_escape(small, sizeof(small), "ab\"cd") == 6);
    CHECK_STR(small, "ab");
}

static void test_json(void)
{
    char out[512];
    ntfy_msg_t m = msg("PigAlarm: LOW TEMPERATURE", "Temperature 9.5 C is below 10.0 C.", "pig,rotating_light, snowflake",
                       5, NTFY_KEY_TEMP, false, 0);
    int n = ntfy_build_json(out, sizeof(out), "pigalarm-abc", &m, 0);
    CHECK(n > 0 && (size_t)n == strlen(out));
    CHECK_STR(out, "{\"topic\":\"pigalarm-abc\",\"title\":\"PigAlarm: LOW TEMPERATURE\","
                   "\"message\":\"Temperature 9.5 C is below 10.0 C.\",\"priority\":5,"
                   "\"tags\":[\"pig\",\"rotating_light\",\"snowflake\"]}");

    /* held while offline: says so; priority clamped; no title or tags: left out */
    m = msg("", "Body \"quoted\"", "", 9, NTFY_KEY_TEST, false, 0);
    n = ntfy_build_json(out, sizeof(out), "t", &m, 3 * 60 + 5);
    CHECK_STR(out, "{\"topic\":\"t\",\"message\":\"Body \\\"quoted\\\"\\n(Held 3 min: no network.)\",\"priority\":5}");
    m.priority = 0;
    ntfy_build_json(out, sizeof(out), "t", &m, 150 * 60);
    CHECK_STR(out, "{\"topic\":\"t\",\"message\":\"Body \\\"quoted\\\"\\n(Held 2 h 30 min: no network.)\",\"priority\":1}");

    /* too small: -1 and an empty string, never a cut-off object */
    char tiny[40];
    m = msg("Title", "A body that will not fit in forty bytes at all", "pig", 3, 0, false, 0);
    CHECK(ntfy_build_json(tiny, sizeof(tiny), "topic", &m, 0) == -1);
    CHECK(tiny[0] == '\0');
}

static void test_topic_url(void)
{
    CHECK(ntfy_topic_valid("pigalarm-k3v9q2mxr7d4wz8h"));
    CHECK(ntfy_topic_valid("A_b-9"));
    CHECK(!ntfy_topic_valid(""));
    CHECK(!ntfy_topic_valid("has space"));
    CHECK(!ntfy_topic_valid("slash/topic"));
    CHECK(!ntfy_topic_valid("dot.topic"));
    char longt[80];
    memset(longt, 'a', 64);
    longt[64] = '\0';
    CHECK(ntfy_topic_valid(longt));
    longt[64] = 'a';
    longt[65] = '\0';
    CHECK(!ntfy_topic_valid(longt));

    CHECK(ntfy_url_valid("https://ntfy.sh"));
    CHECK(ntfy_url_valid("http://192.168.1.20:8080"));
    CHECK(ntfy_url_valid("https://example.com/ntfy/"));
    CHECK(!ntfy_url_valid("ntfy.sh"));
    CHECK(!ntfy_url_valid("https://"));
    CHECK(!ntfy_url_valid("https:///x"));
    CHECK(!ntfy_url_valid("https://ntfy.sh/?x=1"));
    CHECK(!ntfy_url_valid("https://nt fy.sh"));
    CHECK(!ntfy_url_valid("ftp://ntfy.sh"));

    char u[NTFY_URL_MAX] = "https://ntfy.sh//";
    ntfy_url_normalize(u);
    CHECK_STR(u, "https://ntfy.sh");

    uint8_t rnd[16];
    for (int i = 0; i < 16; i++) {
        rnd[i] = (uint8_t)(i * 37 + 3);
    }
    char t[NTFY_TOPIC_MAX];
    ntfy_topic_make(t, sizeof(t), rnd, 16);
    CHECK(strlen(t) == 9 + 16);
    CHECK(strncmp(t, "pigalarm-", 9) == 0);
    CHECK(ntfy_topic_valid(t));
    CHECK(strpbrk(t + 9, "lo01") == NULL);

    char masked[32];
    ntfy_topic_masked(masked, sizeof(masked), "pigalarm-k3v9q2mxr7d4wz8h");
    CHECK_STR(masked, "pigalarm-k3\xe2\x80\xa6(25)");
    ntfy_topic_masked(masked, sizeof(masked), "short");
    CHECK_STR(masked, "sh\xe2\x80\xa6(5)");
    ntfy_topic_masked(masked, sizeof(masked), "");
    CHECK_STR(masked, "(none)");
}

static void test_retry(void)
{
    CHECK(ntfy_backoff_s(1, 0) == 5);
    CHECK(ntfy_backoff_s(2, 0) == 10);
    CHECK(ntfy_backoff_s(4, 503) == 40);
    CHECK(ntfy_backoff_s(7, 0) == 300);
    CHECK(ntfy_backoff_s(50, 0) == 300);
    CHECK(ntfy_backoff_s(1, 429) == 60);
    CHECK(ntfy_backoff_s(9, 429) == 300);

    CHECK(ntfy_classify(200) == NTFY_RESULT_SENT);
    CHECK(ntfy_classify(0) == NTFY_RESULT_RETRY);
    CHECK(ntfy_classify(429) == NTFY_RESULT_RETRY);
    CHECK(ntfy_classify(502) == NTFY_RESULT_RETRY);
    CHECK(ntfy_classify(400) == NTFY_RESULT_DROP);
    CHECK(ntfy_classify(403) == NTFY_RESULT_DROP);
}

static void test_queue(void)
{
    ntfy_queue_t q;
    ntfy_queue_init(&q);
    ntfy_msg_t m;

    /* ALERT, its re-alerts while offline fold into one up-to-date message */
    m = msg("LOW", "9.5 C", "pig", 5, NTFY_KEY_TEMP, false, 1000);
    CHECK(ntfy_queue_push(&q, &m, false));
    m = msg("BATT", "11.9 V", "pig", 4, NTFY_KEY_BATT, false, 2000);
    ntfy_queue_push(&q, &m, false);
    m = msg("[RE-ALERT] LOW", "8.9 C", "pig", 5, NTFY_KEY_TEMP, true, 9000);
    CHECK(ntfy_queue_push(&q, &m, false));
    CHECK(q.count == 2);
    CHECK_STR(ntfy_queue_at(&q, 0)->body, "8.9 C");
    CHECK(ntfy_queue_at(&q, 0)->queued_ms == 1000);    /* waited since the first */

    /* but not into the one being sent right now */
    m = msg("[RE-ALERT] LOW", "8.5 C", "pig", 5, NTFY_KEY_TEMP, true, 9500);
    ntfy_queue_push(&q, &m, true);
    CHECK(q.count == 3);
    CHECK_STR(ntfy_queue_at(&q, 0)->body, "8.9 C");
    CHECK_STR(ntfy_queue_at(&q, 2)->body, "8.5 C");

    /* a CLEAR (not a re-alert) always adds */
    m = msg("Cleared", "11 C", "pig", 3, NTFY_KEY_TEMP, false, 9800);
    ntfy_queue_push(&q, &m, false);
    CHECK(q.count == 4);

    ntfy_queue_pop(&q);
    CHECK_STR(ntfy_queue_at(&q, 0)->title, "BATT");

    /* full: the oldest non-urgent goes, urgent ones stay */
    ntfy_queue_init(&q);
    for (int i = 0; i < NTFY_QUEUE_LEN; i++) {
        char b[16];
        snprintf(b, sizeof(b), "m%d", i);
        m = msg("x", b, "", (i == 0 || i == 1) ? 5 : 3, NTFY_KEY_NONE, false, i);
        CHECK(ntfy_queue_push(&q, &m, false));
    }
    m = msg("x", "new", "", 3, NTFY_KEY_NONE, false, 99);
    CHECK(!ntfy_queue_push(&q, &m, false));
    CHECK(q.count == NTFY_QUEUE_LEN && q.dropped == 1);
    CHECK_STR(ntfy_queue_at(&q, 0)->body, "m0");
    CHECK_STR(ntfy_queue_at(&q, 1)->body, "m1");
    CHECK_STR(ntfy_queue_at(&q, 2)->body, "m3");       /* m2 went */
    CHECK_STR(ntfy_queue_at(&q, NTFY_QUEUE_LEN - 1)->body, "new");

    /* all urgent and the head in flight: the oldest after the head goes */
    ntfy_queue_init(&q);
    for (int i = 0; i < NTFY_QUEUE_LEN; i++) {
        char b[16];
        snprintf(b, sizeof(b), "u%d", i);
        m = msg("x", b, "", 5, NTFY_KEY_NONE, false, i);
        ntfy_queue_push(&q, &m, false);
    }
    m = msg("x", "u-new", "", 5, NTFY_KEY_NONE, false, 99);
    ntfy_queue_push(&q, &m, true);
    CHECK_STR(ntfy_queue_at(&q, 0)->body, "u0");
    CHECK_STR(ntfy_queue_at(&q, 1)->body, "u2");
    CHECK_STR(ntfy_queue_at(&q, NTFY_QUEUE_LEN - 1)->body, "u-new");

    /* wraps around the ring */
    for (int i = 0; i < 40; i++) {
        ntfy_queue_pop(&q);
        m = msg("x", "w", "", 3, NTFY_KEY_NONE, false, i);
        ntfy_queue_push(&q, &m, false);
    }
    CHECK(q.count == NTFY_QUEUE_LEN);
    while (q.count) {
        ntfy_queue_pop(&q);
    }
    CHECK(ntfy_queue_at(&q, 0) == NULL);
}

int main(void)
{
    test_escape();
    test_json();
    test_topic_url();
    test_retry();
    test_queue();
    if (fails) {
        printf("%d failed\n", fails);
        return 1;
    }
    printf("ntfy_msg: all passed\n");
    return 0;
}
