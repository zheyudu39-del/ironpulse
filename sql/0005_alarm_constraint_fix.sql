-- =============================================================================
-- IronPulse schema v5：修正报警事件的时间戳约束
--
-- 问题（tst_alarm 暴露的）：
--   v1 的约束是
--     CHECK ((state < 3) OR (acked_at IS NOT NULL))
--     CHECK ((state < 4) OR (cleared_at IS NOT NULL))
--
--   含义是"Acked(3) 及以后必须有 acked_at"。但实际业务里存在这条路径：
--
--     Active ──条件恢复──► Cleared
--              （操作员还没来得及确认）
--
--   这条路径不经过 Acked，所以 acked_at 是 NULL，直接违反约束。
--   结果：报警能触发、能显示，但清除时写库失败 —— 状态机在内存里正常，
--   数据库却卡在 Active，重启后"幽灵报警"重新出现。
--
-- 正确语义：
--   * state = Acked(3)  → 必须有 acked_at（确认动作本身就要记时间）
--   * state = Cleared(4) → 必须有 cleared_at；acked_at 可选
--
-- 这是一次真实的 schema 演进，也说明"数据库约束是最后一道防线"——
-- 它挡住了一个我自己没预见到的状态路径。
-- =============================================================================

ALTER TABLE app.alarm_event
    DROP CONSTRAINT IF EXISTS alarm_acked_has_time;

ALTER TABLE app.alarm_event
    DROP CONSTRAINT IF EXISTS alarm_cleared_has_time;

-- 确认态必须有确认时间
ALTER TABLE app.alarm_event
    ADD CONSTRAINT alarm_acked_has_time CHECK (
        state <> 3 OR acked_at IS NOT NULL
    );

-- 清除态必须有清除时间（acked_at 可以为空 —— 未确认直接清除是合法的）
ALTER TABLE app.alarm_event
    ADD CONSTRAINT alarm_cleared_has_time CHECK (
        state <> 4 OR cleared_at IS NOT NULL
    );

-- 补充：Acked 之后被清除时，两个时间都要有，且顺序合理
ALTER TABLE app.alarm_event
    ADD CONSTRAINT alarm_clear_after_ack CHECK (
        acked_at IS NULL OR cleared_at IS NULL OR cleared_at >= acked_at
    );
