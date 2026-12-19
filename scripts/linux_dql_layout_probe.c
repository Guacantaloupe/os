#include <linux/stddef.h>
#include <linux/netdevice.h>
#include <linux/dynamic_queue_limits.h>

#define DQL_LAYOUT(name, value) \
    char os_dql_##name[(value) + 1] __attribute__((used))

DQL_LAYOUT(size, sizeof(struct dql));
DQL_LAYOUT(num_queued, offsetof(struct dql, num_queued));
DQL_LAYOUT(adj_limit, offsetof(struct dql, adj_limit));
DQL_LAYOUT(last_obj_cnt, offsetof(struct dql, last_obj_cnt));
DQL_LAYOUT(limit, offsetof(struct dql, limit));
DQL_LAYOUT(num_completed, offsetof(struct dql, num_completed));
DQL_LAYOUT(prev_ovlimit, offsetof(struct dql, prev_ovlimit));
DQL_LAYOUT(prev_num_queued, offsetof(struct dql, prev_num_queued));
DQL_LAYOUT(prev_last_obj_cnt, offsetof(struct dql, prev_last_obj_cnt));
DQL_LAYOUT(lowest_slack, offsetof(struct dql, lowest_slack));
DQL_LAYOUT(slack_start_time, offsetof(struct dql, slack_start_time));
DQL_LAYOUT(max_limit, offsetof(struct dql, max_limit));
DQL_LAYOUT(min_limit, offsetof(struct dql, min_limit));
DQL_LAYOUT(slack_hold_time, offsetof(struct dql, slack_hold_time));
