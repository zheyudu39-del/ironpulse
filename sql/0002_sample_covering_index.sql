-- =============================================================================
-- IronPulse schema v2：时序表的覆盖索引
--
-- 问题（实测）：
--   1600 万行、单分区 919MB 时，"最近 30 天"的降采样查询要 2463ms。
--   EXPLAIN 显示 Bitmap Heap Scan 退化成 lossy（21675 个 lossy block），
--   Rows Removed by Index Recheck = 2,941,882 —— 索引扫出 25 万行，
--   但因为 bitmap 装不下，回表时又逐行重检了近 300 万行。
--
-- 根因：
--   主键 (tag_id, ts) 只包含两列，查 value 必须回表。
--   25 万行回表 = 随机 IO，远超 work_mem 能容纳的 bitmap 大小。
--
-- 解法：
--   建覆盖索引 (tag_id, ts) INCLUDE (value)。
--   这样 min/max/avg/count 全部可以在索引里完成（Index Only Scan），
--   完全不需要回表。代价是索引体积增大约 40%，但查询快一个数量级。
--
-- 为什么不用 BRIN 做主索引：
--   BRIN 适合"按时间范围扫全表"，但本查询还有 tag_id 等值条件。
--   (tag_id, ts) 的 B-tree 能同时满足等值和范围，选择性更好。
--   BRIN(ts) 保留，用于"跨所有 tag 的时间范围查询"（如总量统计）。
-- =============================================================================

-- 覆盖索引：聚合查询的关键
CREATE INDEX IF NOT EXISTS idx_sample_tag_ts_value
    ON ts.sample (tag_id, ts) INCLUDE (value);

-- 说明：分区表上建索引会自动应用到所有现有分区与未来分区。
-- PostgreSQL 11+ 支持这一点，无需逐分区手动建。

-- 让计划器有准确的统计信息（新索引后必须 ANALYZE，否则可能仍选旧计划）
ANALYZE ts.sample;
