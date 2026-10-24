/* Run the production RPMh aggregation function with compiled CPU path tags. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <dt-bindings/interconnect/qcom,icc.h>
typedef uint32_t u32;
typedef uint64_t u64;
#define BIT(n) (1U << (n))
#define max_t(type, a, b) ((type)(a) > (type)(b) ? (type)(a) : (type)(b))
struct qcom_icc_node {
 u64 sum_avg[QCOM_ICC_NUM_BUCKETS];
 u64 max_peak[QCOM_ICC_NUM_BUCKETS];
};
struct icc_node { void *data; u32 init_avg, init_peak; };
/* PRODUCTION AGGREGATOR */
#define CHECK(condition, message) do { if (!(condition)) { fputs(message "\n", stderr); return 1; } } while (0)
int main(int argc, char **argv)
{
 CHECK(argc == 2, "CPU tag argument missing");
 u32 tag = strtoul(argv[1], NULL, 10), avg = 0, peak = 0;
 struct qcom_icc_node q = {0};
 struct icc_node n = { .data = &q };
 CHECK(qcom_icc_aggregate(&n, tag, 100, 6000, &avg, &peak) == 0, "aggregation failed");
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_SLEEP] == 0 && q.max_peak[QCOM_ICC_BUCKET_SLEEP] == 0,
       "CPU memory bandwidth leaked into sleep bucket");
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_AMC] == 100 && q.max_peak[QCOM_ICC_BUCKET_AMC] == 6000,
       "awake CPU bandwidth changed");
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_WAKE] == 100 && q.max_peak[QCOM_ICC_BUCKET_WAKE] == 6000,
       "wake CPU bandwidth changed");
 qcom_icc_aggregate(&n, tag, 200, 3000, &avg, &peak);
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_AMC] == 300 && q.max_peak[QCOM_ICC_BUCKET_AMC] == 6000,
       "multiple CPU requests aggregated incorrectly");
 qcom_icc_aggregate(&n, QCOM_ICC_TAG_ALWAYS, 512, 1000, &avg, &peak);
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_SLEEP] == 512 && q.max_peak[QCOM_ICC_BUCKET_SLEEP] == 1000,
       "independent sleep consumer was lost");
 qcom_icc_aggregate(&n, 0, 64, 7000, &avg, &peak);
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_SLEEP] == 576 && q.max_peak[QCOM_ICC_BUCKET_SLEEP] == 7000,
       "default ALWAYS consumer changed");
 qcom_icc_aggregate(&n, QCOM_ICC_TAG_SLEEP, 4, 9000, &avg, &peak);
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_SLEEP] == 580 && q.max_peak[QCOM_ICC_BUCKET_SLEEP] == 9000,
       "sleep-only consumer changed");
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_AMC] == 876 && q.max_peak[QCOM_ICC_BUCKET_AMC] == 7000,
       "sleep-only consumer changed awake bandwidth");
 q = (struct qcom_icc_node){0}; n.init_avg = 800; n.init_peak = 10000;
 qcom_icc_aggregate(&n, tag, 100, 6000, &avg, &peak);
 CHECK(q.sum_avg[QCOM_ICC_BUCKET_SLEEP] == 800 && q.max_peak[QCOM_ICC_BUCKET_SLEEP] == 10000,
       "boot safety floor was lost");
 puts("PASS: CPU sleep release, active/wake preservation, other consumers and boot floors");
 return 0;
}
