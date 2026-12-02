-- =============================================================================
-- IronPulse schema v1
--
-- 分 schema 的理由：
--   ref   参考数据（设备、点位）—— 变更少，可缓存
--   ts    时序样本 —— 体量最大，按月分区，可独立归档
--   app   业务数据（报警、工单、用户）—— 保持小体积，便于备份
--   audit 操作审计 —— 只追加
--
-- 约定：
--   * 时间一律 timestamptz（不带时区的时间在工业现场是灾难）
--   * 主键用 bigint GENERATED ALWAYS AS IDENTITY，不用随机 UUID
--     （随机主键导致 B-tree 插入点分散、写放大，时序表尤其致命）
--   * 外键 ON DELETE RESTRICT，禁止级联误删
-- =============================================================================

CREATE SCHEMA IF NOT EXISTS app;
CREATE SCHEMA IF NOT EXISTS ref;
CREATE SCHEMA IF NOT EXISTS ts;
CREATE SCHEMA IF NOT EXISTS audit;

-- ---- 迁移版本表 --------------------------------------------------------------
CREATE TABLE IF NOT EXISTS app.schema_version (
    version     INTEGER     PRIMARY KEY,
    name        TEXT        NOT NULL,
    applied_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- ---- ref：设备与点位 ---------------------------------------------------------
CREATE TABLE IF NOT EXISTS ref.device (
    id          BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    code        TEXT        NOT NULL,
    name        TEXT        NOT NULL,
    protocol    TEXT        NOT NULL DEFAULT 'modbus-tcp',
    endpoint    TEXT        NOT NULL,
    enabled     BOOLEAN     NOT NULL DEFAULT TRUE,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    CONSTRAINT device_code_unique UNIQUE (code)
);

CREATE TABLE IF NOT EXISTS ref.tag (
    id            BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    device_id     BIGINT      NOT NULL REFERENCES ref.device(id) ON DELETE RESTRICT,
    code          TEXT        NOT NULL,
    name          TEXT        NOT NULL,
    unit          TEXT        NOT NULL DEFAULT '',
    register_addr SMALLINT    NOT NULL,
    scale         DOUBLE PRECISION NOT NULL DEFAULT 1.0,
    -- 注意：不能叫 offset —— 它是 PostgreSQL 的保留字（FETCH ... OFFSET），
    -- 不报错但会让 DDL 在某些上下文里解析失败。加前缀规避。
    value_offset  DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    range_low     DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    range_high    DOUBLE PRECISION NOT NULL DEFAULT 0.0,
    -- 点位编码在同一设备内唯一
    CONSTRAINT tag_device_code_unique UNIQUE (device_id, code),
    CONSTRAINT tag_range_valid CHECK (range_high > range_low)
);

-- 按设备查点位：设备详情页高频查询
CREATE INDEX IF NOT EXISTS idx_tag_device ON ref.tag(device_id);

-- ---- ts：时序样本（按月 RANGE 分区） ------------------------------------------
-- 分区表的好处：查询"最近 1 小时"只扫当前分区；历史分区可 DETACH 归档。
-- BRIN 索引体积约为 B-tree 的百分之一，非常适合"只追加、按时间范围查"的时序数据。
CREATE TABLE IF NOT EXISTS ts.sample (
    tag_id   BIGINT           NOT NULL,
    ts       TIMESTAMPTZ      NOT NULL,
    value    DOUBLE PRECISION NOT NULL,
    quality  SMALLINT         NOT NULL DEFAULT 0,
    PRIMARY KEY (tag_id, ts)
) PARTITION BY RANGE (ts);

-- v1 先建当前月与下个月的分区；W3 加自动建分区函数
DO $$
DECLARE
    start_month DATE := date_trunc('month', now())::date;
    part_name   TEXT;
BEGIN
    FOR i IN 0..1 LOOP
        part_name := format('sample_%s', to_char(start_month + (i || ' month')::interval, 'YYYYMM'));
        EXECUTE format(
            'CREATE TABLE IF NOT EXISTS ts.%I PARTITION OF ts.sample FOR VALUES FROM (%L) TO (%L)',
            part_name,
            start_month + (i || ' month')::interval,
            start_month + ((i + 1) || ' month')::interval);
    END LOOP;
END $$;

-- BRIN：按 ts 的范围扫描（"最近 7 天"这类查询）
CREATE INDEX IF NOT EXISTS idx_sample_ts_brin ON ts.sample USING BRIN (ts);

-- 注意：分区表上不能建跨分区唯一索引，所以 tag_id 没有单独索引；
-- PK(tag_id, ts) 在每个分区内提供 (tag_id, ts) 的 B-tree，够用。

-- ---- app：报警 ---------------------------------------------------------------
CREATE TABLE IF NOT EXISTS app.alarm_rule (
    id           BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    tag_id       BIGINT      NOT NULL REFERENCES ref.tag(id) ON DELETE RESTRICT,
    name         TEXT        NOT NULL,
    rule_type    SMALLINT    NOT NULL,     -- 0=High 1=Low 2=Rate 3=Deadband
    severity     SMALLINT    NOT NULL DEFAULT 1,
    threshold    DOUBLE PRECISION NOT NULL,
    deadband     DOUBLE PRECISION NOT NULL DEFAULT 0,
    for_seconds  INTEGER     NOT NULL DEFAULT 0,
    enabled      BOOLEAN     NOT NULL DEFAULT TRUE,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE INDEX IF NOT EXISTS idx_alarm_rule_tag ON app.alarm_rule(tag_id) WHERE enabled;

CREATE TABLE IF NOT EXISTS app.alarm_event (
    id             BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    rule_id        BIGINT      NOT NULL REFERENCES app.alarm_rule(id) ON DELETE RESTRICT,
    tag_id         BIGINT      NOT NULL,
    rule_name      TEXT        NOT NULL,      -- 冗余：规则改名后历史事件仍可读
    severity       SMALLINT    NOT NULL,
    state          SMALLINT    NOT NULL,      -- 0=Normal 1=Pending 2=Active 3=Acked 4=Cleared
    trigger_value  DOUBLE PRECISION NOT NULL,
    raised_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    acked_at       TIMESTAMPTZ,
    acked_by       TEXT,
    cleared_at     TIMESTAMPTZ,
    version        INTEGER     NOT NULL DEFAULT 0,
    -- 状态与时间戳的一致性约束（数据库是最后一道防线）
    CONSTRAINT alarm_acked_has_time CHECK (
        (state < 3) OR (acked_at IS NOT NULL)),
    CONSTRAINT alarm_cleared_has_time CHECK (
        (state < 4) OR (cleared_at IS NOT NULL))
);

-- 报警中心默认查"未确认的"，部分索引只覆盖活跃报警，体积很小
CREATE INDEX IF NOT EXISTS idx_alarm_open
    ON app.alarm_event(raised_at DESC)
    WHERE state IN (1, 2);

CREATE INDEX IF NOT EXISTS idx_alarm_rule_time
    ON app.alarm_event(rule_id, raised_at DESC);

-- ---- app：工单（W7 用，先建表） ----------------------------------------------
CREATE TABLE IF NOT EXISTS app.work_order (
    id            BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    code          TEXT        NOT NULL,
    alarm_id      BIGINT      REFERENCES app.alarm_event(id) ON DELETE SET NULL,
    title         TEXT        NOT NULL,
    assignee      TEXT,
    state         SMALLINT    NOT NULL DEFAULT 0,  -- 0=draft 1=released 2=in_progress 3=done 4=closed
    version       INTEGER     NOT NULL DEFAULT 0,
    created_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at    TIMESTAMPTZ NOT NULL DEFAULT now(),
    CONSTRAINT work_order_code_unique UNIQUE (code)
);

CREATE INDEX IF NOT EXISTS idx_work_order_state ON app.work_order(state, created_at DESC);

-- ---- audit：操作日志（只追加） ------------------------------------------------
CREATE TABLE IF NOT EXISTS audit.operation_log (
    id          BIGINT      GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    actor       TEXT        NOT NULL DEFAULT 'system',
    action      TEXT        NOT NULL,
    entity      TEXT        NOT NULL,
    entity_id   BIGINT,
    before      JSONB,
    after       JSONB,
    request_id  UUID,
    duration_ms INTEGER,
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now()
);

CREATE INDEX IF NOT EXISTS idx_audit_time ON audit.operation_log(created_at DESC);
CREATE INDEX IF NOT EXISTS idx_audit_entity ON audit.operation_log(entity, entity_id);

-- ---- 种子数据：一台模拟设备 + 10 个点位 --------------------------------------
-- 用 ON CONFLICT DO NOTHING 保证迁移可重复执行
INSERT INTO ref.device (code, name, protocol, endpoint)
VALUES ('SIM-001', '模拟设备 1 号', 'sim', 'sim://')
ON CONFLICT (code) DO NOTHING;

INSERT INTO ref.tag (device_id, code, name, unit, register_addr, scale, range_low, range_high)
SELECT d.id, t.code, t.name, t.unit, t.addr, 1.0, t.lo, t.hi
FROM ref.device d,
     (VALUES ('temp',      '温度',     '°C',  0::smallint, 0.0,  120.0),
             ('pressure',  '压力',     'kPa', 1::smallint, 0.0,  500.0),
             ('speed',     '转速',     'rpm', 2::smallint, 0.0,  3000.0),
             ('current',   '电流',     'A',   3::smallint, 0.0,  50.0),
             ('voltage',   '电压',     'V',   4::smallint, 0.0,  400.0),
             ('vibration', '振动',     'mm/s',5::smallint, 0.0,  20.0),
             ('flow',      '流量',     'L/min',6::smallint,0.0, 200.0),
             ('level',     '液位',     '%',   7::smallint, 0.0,  100.0),
             ('power',     '功率',     'kW',  8::smallint, 0.0,  100.0),
             ('run',       '运行状态', '',    9::smallint, 0.0,  1.0)) AS t(code, name, unit, addr, lo, hi)
WHERE d.code = 'SIM-001'
ON CONFLICT (device_id, code) DO NOTHING;
