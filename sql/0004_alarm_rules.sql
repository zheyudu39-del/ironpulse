-- =============================================================================
-- IronPulse schema v4：默认报警规则
--
-- 规则类型（rule_type）：
--   0 = HighLimit    高于阈值触发
--   1 = LowLimit     低于阈值触发
--   2 = RateOfChange 变化率超限
--   3 = Deadband     偏离中心值超过死区
--
-- 每条规则都覆盖一个真实场景，不是随便凑数：
--   * 温度高限 + 回差 + 10 秒持续  → 演示"去抖"（注入过热时不会刷屏）
--   * 压力低限 + 5 秒持续          → 演示"低压保护"
--   * 转速高限 + 0 秒              → 演示"零延迟触发"
--   * 振动变化率                   → 演示"变化率规则"
--   * 液位死区                     → 演示"回差型"
--
-- tag_id 编码：deviceIndex * 100 + slot + 1
--   设备 0 的点位是 1..10，设备 1 是 101..110。
--   这里只给"设备 0"配规则，避免一次注入产生 12 条重复报警。
--
-- 幂等性：alarm_rule 没有天然唯一键（同一 tag 可以有多条规则），
--   所以用 DO 块按 name 判重，而不是 ON CONFLICT。
-- =============================================================================

DO $$
DECLARE
    r RECORD;
BEGIN
    FOR r IN
        SELECT * FROM (VALUES
            ('温度过高',  1::bigint, 0::smallint, 2::smallint, 100.0::float8, 5.0::float8,  10),
            ('压力过低',  2::bigint, 1::smallint, 1::smallint, 150.0::float8, 20.0::float8,  5),
            ('转速超限',  3::bigint, 0::smallint, 1::smallint, 2200.0::float8, 100.0::float8, 0),
            ('电流突变',  4::bigint, 2::smallint, 1::smallint, 8.0::float8,   0.0::float8,   0),
            ('液位异常',  8::bigint, 3::smallint, 1::smallint, 60.0::float8,  25.0::float8,  3)
        ) AS t(name, tag_id, rule_type, severity, threshold, deadband, for_seconds)
    LOOP
        IF NOT EXISTS (SELECT 1 FROM app.alarm_rule WHERE name = r.name) THEN
            INSERT INTO app.alarm_rule
                (tag_id, name, rule_type, severity, threshold, deadband, for_seconds, enabled)
            VALUES
                (r.tag_id, r.name, r.rule_type, r.severity,
                 r.threshold, r.deadband, r.for_seconds, TRUE);
        END IF;
    END LOOP;
END $$;
