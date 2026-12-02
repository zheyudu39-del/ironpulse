-- =============================================================================
-- IronPulse schema v3：可拖拽仪表盘的布局持久化
--
-- 为什么用 JSONB 而不是关系表：
--   看板布局是"整体读写"的文档型数据 —— 保存时整份提交，加载时整份取回，
--   没有"只查某个 widget"的需求。为它建 widgets 表会引入不必要的 join 与
--   事务复杂度，收益为零。
--
--   反过来，需要按字段过滤/排序的数据绝不该塞进 JSONB
--   （如报警状态、设备编号），那些已经在 app / ref schema 里是独立列。
--
-- 乐观锁：
--   version 列 + UPDATE ... WHERE version = $n
--   影响行数 0 即冲突。这比 SELECT FOR UPDATE 更适合"多人偶尔同时编辑"的场景，
--   因为不需要持有锁等待用户操作。
-- =============================================================================

CREATE TABLE IF NOT EXISTS app.dashboard (
    id          BIGINT      PRIMARY KEY,
    name        TEXT        NOT NULL,
    spec        JSONB       NOT NULL,
    version     INTEGER     NOT NULL DEFAULT 1,
    owner       TEXT        NOT NULL DEFAULT 'default',
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),

    -- 结构约束：spec 必须是对象且含 widgets 数组。
    -- 数据库是最后一道防线 —— 应用层写错时不至于把脏数据存进去。
    CONSTRAINT dashboard_spec_shape CHECK (
        jsonb_typeof(spec) = 'object'
        AND jsonb_typeof(spec -> 'widgets') = 'array'
    )
);

-- GIN 索引：支持"哪些看板包含某种图表"这类查询（演示用，实际价值不大，
-- 但能说明 JSONB 是可以被索引的）
CREATE INDEX IF NOT EXISTS idx_dashboard_spec_gin
    ON app.dashboard USING GIN (spec jsonb_path_ops);

-- 默认看板（与 DashboardModel::resetToDefault 保持一致）
INSERT INTO app.dashboard (id, name, spec, version)
VALUES (
    1,
    '默认看板',
    '{"name":"默认看板","columns":12,"widgets":[
        {"id":1,"tagId":1,"kind":"trend","title":"温度趋势","col":0,"row":0,"colSpan":4,"rowSpan":1},
        {"id":2,"tagId":2,"kind":"trend","title":"压力趋势","col":4,"row":0,"colSpan":4,"rowSpan":1},
        {"id":3,"tagId":3,"kind":"trend","title":"转速趋势","col":8,"row":0,"colSpan":4,"rowSpan":1},
        {"id":4,"tagId":4,"kind":"value","title":"电流","col":0,"row":1,"colSpan":2,"rowSpan":1},
        {"id":5,"tagId":5,"kind":"value","title":"电压","col":2,"row":1,"colSpan":2,"rowSpan":1},
        {"id":6,"tagId":6,"kind":"value","title":"振动","col":4,"row":1,"colSpan":2,"rowSpan":1},
        {"id":7,"tagId":7,"kind":"value","title":"流量","col":6,"row":1,"colSpan":2,"rowSpan":1},
        {"id":8,"tagId":8,"kind":"value","title":"液位","col":8,"row":1,"colSpan":2,"rowSpan":1},
        {"id":9,"tagId":9,"kind":"value","title":"功率","col":10,"row":1,"colSpan":2,"rowSpan":1}
    ]}'::jsonb,
    1
)
ON CONFLICT (id) DO NOTHING;
