-- =============================================================================
-- IronPulse schema v7：变更通知触发器
--
-- 目的：多客户端实时同步。A 确认报警 → B 的界面立即刷新，不用轮询。
--
-- 为什么用触发器而不是在应用层发 NOTIFY：
--   应用层发需要每条写路径都记得调用，漏一处就同步失效。
--   触发器在数据库层，任何写入（包括 psql 手工改、将来的其他服务）都会触发。
--
-- payload 只推 id，不推完整内容：
--   NOTIFY 的 payload 上限 8000 字节。推完整 JSON 在大对象时会失败，
--   而且客户端拿到 id 后自己查能保证读到的是最新状态（避免推送内容过期）。
--
-- 注意：NOTIFY 在事务提交后才真正发出，回滚不会发 —— 这是正确语义。
-- =============================================================================

CREATE OR REPLACE FUNCTION app.notify_change() RETURNS trigger AS $$
DECLARE
    payload TEXT;
BEGIN
    -- 取主键：DELETE 用 OLD，其余用 NEW
    IF TG_OP = 'DELETE' THEN
        payload := OLD.id::text;
    ELSE
        payload := NEW.id::text;
    END IF;

    PERFORM pg_notify(TG_ARGV[0], payload);
    RETURN NULL;   -- AFTER 触发器，返回值被忽略
END;
$$ LANGUAGE plpgsql;

-- 报警变更
DROP TRIGGER IF EXISTS trg_alarm_notify ON app.alarm_event;
CREATE TRIGGER trg_alarm_notify
    AFTER INSERT OR UPDATE OR DELETE ON app.alarm_event
    FOR EACH ROW EXECUTE FUNCTION app.notify_change('alarm_changed');

-- 工单变更
DROP TRIGGER IF EXISTS trg_work_order_notify ON app.work_order;
CREATE TRIGGER trg_work_order_notify
    AFTER INSERT OR UPDATE OR DELETE ON app.work_order
    FOR EACH ROW EXECUTE FUNCTION app.notify_change('work_order_changed');
