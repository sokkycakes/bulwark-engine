//! PurrNet accounts for lounge players (docs/spec/purr-accounts.md).
//!
//! A player signs in to PurrNet in the game, asks PurrNet for a one-time
//! server ticket and hands it to `purr_link`. This module redeems the ticket
//! with PurrNet's server API (secret key), so a lounge identity is tied to a
//! PurrNet player id only when PurrNet itself says the ticket is theirs.
//!
//! PurrNet holds the real copy of the fighter record (player data key
//! `server.stiletto_record`, which a player's own client may read but never
//! write). The `fighter_record` table stays the lounge's working copy: it is
//! adopted from PurrNet on link, and every recorded set is queued in
//! `purr_outbox` and written back by the scheduled `purr_flush` procedure.
//!
//! The secret key lives only in the private `purr_config` row, set by an
//! operator with `purr_configure`, and is never logged or returned.
//! Players who never link keep using the lounge exactly as before.
use super::*;

/// PurrNet player data key holding the fighter record. `server.*` keys are
/// read-only to the player's own client under PurrNet's default policy.
pub const RECORD_KEY: &str = "server.stiletto_record";
/// Outbox rows are retried this long after a failed write.
const RETRY_MICROS: i64 = 30_000_000;
/// Outbox rows handled per `purr_flush` run (PurrNet allows a server 1,200
/// requests a minute per project and scope).
const FLUSH_BATCH: usize = 20;
/// Per-request timeout towards PurrNet.
const HTTP_TIMEOUT: Duration = Duration::from_secs(10);

#[table(accessor = purr_config)]
pub struct PurrConfig {
    #[primary_key]
    pub id: u8,
    /// e.g. "https://backend.purrnet.dev"
    pub backend_url: String,
    /// The project's secret key (sk_...). Private table: never subscribe-able.
    pub secret_key: String,
    /// PurrNet scope, "production" unless testing.
    pub scope: String,
}

/// Which PurrNet player a lounge identity proved to be. Private: PurrNet
/// player ids can carry platform ids (steam:7656...).
#[table(accessor = purr_account)]
pub struct PurrLink {
    #[primary_key]
    pub identity: Identity,
    #[unique]
    pub purr_id: String,
    pub linked_at: Timestamp,
}

/// What every lounge client may see about a linked player.
#[table(accessor = purr_profile, public)]
pub struct PurrProfile {
    #[primary_key]
    pub identity: Identity,
    pub relay_id: u32,
    pub linked_at: Timestamp,
}

/// Fighter records waiting to be written to PurrNet.
#[table(accessor = purr_outbox)]
pub struct PurrOutbox {
    #[primary_key]
    pub identity: Identity,
    pub queued_at: Timestamp,
    pub not_before: Timestamp,
    pub tries: u32,
}

#[table(accessor = purr_flush_tick, scheduled(purr_flush))]
pub struct PurrFlushTick {
    #[primary_key]
    #[auto_inc]
    pub scheduled_id: u64,
    pub scheduled_at: ScheduleAt,
}

#[derive(Clone)]
struct Cfg {
    backend: String,
    key: String,
    scope: String,
}

fn cfg_of(db: &spacetimedb::Local) -> Option<Cfg> {
    db.purr_config()
        .id()
        .find(0)
        .filter(|c| !c.secret_key.is_empty())
        .map(|c| Cfg { backend: c.backend_url, key: c.secret_key, scope: c.scope })
}

/// Percent-encodes a path segment (PurrNet ids look like "steam:7656...").
pub fn enc(s: &str) -> String {
    let mut out = String::with_capacity(s.len() * 3);
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

/// A PurrNet player id as sign-in returns it: "<provider>:<id>", printable,
/// no spaces, at most 200 bytes.
pub fn valid_purr_id(s: &str) -> bool {
    !s.is_empty() && s.len() <= 200 && s.contains(':') && s.bytes().all(|b| b.is_ascii_graphic())
}

/// A server ticket: "pt_" + url-safe base64.
pub fn valid_ticket(s: &str) -> bool {
    s.len() > 3
        && s.len() <= 128
        && s.starts_with("pt_")
        && s[3..].bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
}

/// Backend URL rule: https, or plain http to this machine (tests only;
/// SpacetimeDB itself refuses loopback unless built for tests).
pub fn valid_backend(url: &str) -> bool {
    if let Some(rest) = url.strip_prefix("https://") {
        return !rest.is_empty() && !rest.contains(['@', ' ', '?', '#']);
    }
    if let Some(rest) = url.strip_prefix("http://") {
        let host = rest.split(['/', ':']).next().unwrap_or("");
        return host == "127.0.0.1" || host == "localhost";
    }
    false
}

/// One HTTP call to PurrNet's server API. Returns (status, body).
fn call(ctx: &mut ProcedureContext, cfg: &Cfg, method: &str, path: &str, body: Option<String>) -> Result<(u16, String), String> {
    use spacetimedb::http::{Request, Timeout};
    let mut b = Request::builder()
        .uri(format!("{}{}", cfg.backend, path))
        .method(method)
        .header("Authorization", format!("Bearer {}", cfg.key))
        .header("X-Purr-Scope", cfg.scope.as_str())
        .extension(Timeout::from(TimeDuration::from(HTTP_TIMEOUT)));
    if body.is_some() {
        b = b.header("Content-Type", "application/json");
    }
    let req = b.body(body.unwrap_or_default()).map_err(|_| "could not build the PurrNet request".to_string())?;
    match ctx.http.send(req) {
        Ok(resp) => {
            let (parts, body) = resp.into_parts();
            Ok((parts.status.as_u16(), body.into_string_lossy()))
        }
        // The error names the host problem, never the key.
        Err(e) => Err(format!("PurrNet unreachable: {e}")),
    }
}

fn error_code(body: &str) -> String {
    serde_json::from_str::<Value>(body)
        .ok()
        .and_then(|v| v["code"].as_str().map(str::to_string))
        .unwrap_or_default()
}

/// Operator only. Sets (or with an empty key, clears) the PurrNet server
/// settings. `scope` "" means "production".
#[reducer]
pub fn purr_configure(ctx: &ReducerContext, backend_url: String, secret_key: String, scope: String) -> R {
    if !is_operator(ctx) {
        return Err("operators only".into());
    }
    ctx.db.purr_config().id().delete(0);
    if secret_key.is_empty() {
        log::info!("PurrNet settings cleared");
        return Ok(());
    }
    let backend = backend_url.trim().trim_end_matches('/').to_string();
    if !valid_backend(&backend) {
        return Err("backend_url must be https://...".into());
    }
    let key = secret_key.trim().to_string();
    if !key.starts_with("sk_") || key.len() > 200 || !key.bytes().all(|b| b.is_ascii_graphic()) {
        return Err("secret_key must be the project's sk_ key".into());
    }
    let scope = if scope.trim().is_empty() { "production".to_string() } else { rules::clip(scope.trim(), 64) };
    ctx.db.purr_config().insert(PurrConfig { id: 0, backend_url: backend.clone(), secret_key: key, scope });
    log::info!("PurrNet settings set for {backend}");
    Ok(())
}

/// Operator only. Checks the stored settings against PurrNet without
/// touching any player: redeems a made-up ticket, which a working secret
/// key answers with `ticket_rejected`. Returns
/// `{configured, backend, scope, status, code, key_ok}`.
#[procedure]
pub fn purr_check(ctx: &mut ProcedureContext) -> Result<String, String> {
    let sender = ctx.sender();
    let cfg = ctx.try_with_tx(|tx| {
        if tx.db.operator().identity().find(sender).is_none() {
            return Err("operators only".to_string());
        }
        Ok(cfg_of(&tx.db))
    })?;
    let Some(cfg) = cfg else {
        return Ok(json!({ "configured": false }).to_string());
    };
    let body = json!({ "playerId": "system-uuid:000000000000000000000000", "ticket": format!("pt_{}", "A".repeat(43)) }).to_string();
    let (status, resp) = call(ctx, &cfg, "POST", "/api/server/tickets/verify", Some(body))?;
    let code = error_code(&resp);
    Ok(json!({
        "configured": true, "backend": cfg.backend, "scope": cfg.scope,
        "status": status, "code": code, "key_ok": status == 403 && code == "ticket_rejected",
    })
    .to_string())
}

/// Ties the caller's lounge identity to the PurrNet player that `ticket`
/// proves (from `POST /api/player/ticket`, one use, 2 minutes). Returns
/// `{linked: true, record: "adopted"|"pushed"|"none"}`.
#[procedure]
pub fn purr_link(ctx: &mut ProcedureContext, player_id: String, ticket: String) -> Result<String, String> {
    if !valid_purr_id(&player_id) || !valid_ticket(&ticket) {
        return Err("bad player id or ticket".into());
    }
    let sender = ctx.sender();
    let cfg = ctx.try_with_tx(|tx| {
        tx.db.player().identity().find(sender).ok_or("say hello first")?;
        cfg_of(&tx.db).ok_or_else(|| "PurrNet accounts are not set up on this server".to_string())
    })?;

    // 1. PurrNet decides whether this ticket is this player's.
    let body = json!({ "playerId": player_id, "ticket": ticket }).to_string();
    let (status, resp) = call(ctx, &cfg, "POST", "/api/server/tickets/verify", Some(body))?;
    if status != 200 {
        return Err(match error_code(&resp).as_str() {
            "ticket_rejected" => "PurrNet rejected the ticket (expired, used or not yours); sign in again".into(),
            "player_banned" => "this PurrNet account is banned".into(),
            "" => format!("PurrNet answered HTTP {status}"),
            c => format!("PurrNet refused: {c}"),
        });
    }
    let v: Value = serde_json::from_str(&resp).map_err(|_| "PurrNet sent an unreadable answer")?;
    if v["valid"].as_bool() != Some(true) || v["playerId"].as_str() != Some(player_id.as_str()) {
        return Err("PurrNet did not confirm the ticket".into());
    }

    // 2. PurrNet's copy of the record, if any.
    let path = format!("/api/server/players/{}/data/{}", enc(&player_id), RECORD_KEY);
    let (st, resp) = call(ctx, &cfg, "GET", &path, None)?;
    let remote: Option<Record> = match st {
        200 => serde_json::from_str::<Value>(&resp)
            .ok()
            .and_then(|v| serde_json::from_value::<Record>(v["value"].clone()).ok()),
        404 => None,
        s => return Err(format!("PurrNet answered HTTP {s} reading the fighter record")),
    };

    // 3. Record the link; PurrNet's record wins over the lounge's.
    let now = ctx.timestamp;
    let pid = player_id.clone();
    let rem = remote.clone();
    let push = ctx.try_with_tx(move |tx| -> Result<Option<String>, String> {
        let db = &tx.db;
        let me = db.player().identity().find(sender).ok_or("say hello first")?;
        if let Some(old) = db.purr_account().purr_id().find(pid.clone()) {
            if old.identity != sender {
                // The same PurrNet account on another PC: it moves here.
                db.purr_account().identity().delete(old.identity);
                db.purr_profile().identity().delete(old.identity);
                db.purr_outbox().identity().delete(old.identity);
            }
        }
        db.purr_account().identity().delete(sender);
        db.purr_account().insert(PurrLink { identity: sender, purr_id: pid.clone(), linked_at: now });
        db.purr_profile().identity().delete(sender);
        db.purr_profile().insert(PurrProfile { identity: sender, relay_id: me.relay_id, linked_at: now });
        match &rem {
            Some(rec) => {
                let row = FighterRecord {
                    identity: sender,
                    relay_id: me.relay_id,
                    name: me.name.clone(),
                    sets: rec.sets,
                    wins: rec.wins,
                    losses: rec.losses,
                    active_days: rec.seniority(),
                    json: serde_json::to_string(rec).unwrap_or_default(),
                };
                if db.fighter_record().identity().find(sender).is_some() {
                    db.fighter_record().identity().update(row);
                } else {
                    db.fighter_record().insert(row);
                }
                Ok(None)
            }
            None => Ok(db.fighter_record().identity().find(sender).map(|r| r.json)),
        }
    })?;

    let record = if remote.is_some() {
        "adopted"
    } else if let Some(json_rec) = push {
        let value: Value = serde_json::from_str(&json_rec).unwrap_or(json!({}));
        let (st, _) = call(ctx, &cfg, "PUT", &path, Some(json!({ "value": value }).to_string()))?;
        if !(200..300).contains(&st) {
            // Not fatal: the outbox retries it.
            ctx.with_tx(|tx| queue_tx(tx, sender));
        }
        "pushed"
    } else {
        "none"
    };
    Ok(json!({ "linked": true, "record": record }).to_string())
}

/// Forgets the caller's PurrNet link (their PurrNet data stays).
#[reducer]
pub fn purr_unlink(ctx: &ReducerContext) -> R {
    let who = ctx.sender();
    ctx.db.purr_account().identity().delete(who);
    ctx.db.purr_profile().identity().delete(who);
    ctx.db.purr_outbox().identity().delete(who);
    Ok(())
}

fn ensure_tick(db: &spacetimedb::Local, at: Timestamp) {
    if db.purr_flush_tick().iter().next().is_none() {
        db.purr_flush_tick().insert(PurrFlushTick { scheduled_id: 0, scheduled_at: at.into() });
    }
}

fn queue_tx(tx: &spacetimedb::TxContext, who: Identity) {
    queue_db(&tx.db, who, tx.timestamp);
}

fn queue_db(db: &spacetimedb::Local, who: Identity, now: Timestamp) {
    if db.purr_account().identity().find(who).is_none() {
        return;
    }
    db.purr_outbox().identity().delete(who);
    db.purr_outbox().insert(PurrOutbox { identity: who, queued_at: now, not_before: now, tries: 0 });
    ensure_tick(db, now);
}

/// Called by `set_report` for each player whose record changed.
pub(super) fn queue_record(ctx: &ReducerContext, who: Identity) {
    queue_db(&ctx.db, who, ctx.timestamp);
}

/// Keeps a linked player's public profile row on their current relay id.
pub(super) fn touch_profile(ctx: &ReducerContext, who: Identity, relay_id: u32) {
    if let Some(mut p) = ctx.db.purr_profile().identity().find(who) {
        if p.relay_id != relay_id {
            p.relay_id = relay_id;
            ctx.db.purr_profile().identity().update(p);
        }
    }
}

pub(super) fn is_linked(db: &spacetimedb::Local, who: Identity) -> bool {
    db.purr_account().identity().find(who).is_some()
}

/// Writes queued fighter records to PurrNet, a batch per run, and
/// reschedules itself while anything is left.
#[procedure]
pub fn purr_flush(ctx: &mut ProcedureContext, _arg: PurrFlushTick) {
    let now = ctx.timestamp;
    let (cfg, jobs) = ctx.with_tx(|tx| {
        let db = &tx.db;
        let cfg = cfg_of(db);
        let jobs: Vec<(Identity, String, String)> = db
            .purr_outbox()
            .iter()
            .filter(|o| o.not_before <= now)
            .take(FLUSH_BATCH)
            .filter_map(|o| {
                let link = db.purr_account().identity().find(o.identity)?;
                let rec = db.fighter_record().identity().find(o.identity)?;
                Some((o.identity, link.purr_id, rec.json))
            })
            .collect();
        (cfg, jobs)
    });
    let mut done = Vec::new();
    let mut failed = Vec::new();
    if let Some(cfg) = cfg {
        for (who, pid, rec) in jobs {
            let value: Value = serde_json::from_str(&rec).unwrap_or(json!({}));
            let path = format!("/api/server/players/{}/data/{}", enc(&pid), RECORD_KEY);
            match call(ctx, &cfg, "PUT", &path, Some(json!({ "value": value }).to_string())) {
                Ok((st, _)) if (200..300).contains(&st) => done.push(who),
                Ok((st, _)) => {
                    log::warn!("PurrNet record write answered HTTP {st}");
                    failed.push(who)
                }
                Err(e) => {
                    log::warn!("{e}");
                    failed.push(who)
                }
            }
        }
    }
    ctx.with_tx(|tx| {
        let db = &tx.db;
        for who in &done {
            // A newer set may have been queued meanwhile; keep that one.
            if let Some(o) = db.purr_outbox().identity().find(*who) {
                if o.queued_at <= now {
                    db.purr_outbox().identity().delete(*who);
                }
            }
        }
        for who in &failed {
            if let Some(mut o) = db.purr_outbox().identity().find(*who) {
                o.tries += 1;
                o.not_before = Timestamp::from_micros_since_unix_epoch(tx.timestamp.to_micros_since_unix_epoch() + RETRY_MICROS);
                db.purr_outbox().identity().update(o);
            }
        }
        // Links that went away leave nothing to write.
        let orphans: Vec<Identity> =
            db.purr_outbox().iter().filter(|o| db.purr_account().identity().find(o.identity).is_none()).map(|o| o.identity).collect();
        for who in orphans {
            db.purr_outbox().identity().delete(who);
        }
        if let Some(next) = db.purr_outbox().iter().map(|o| o.not_before).min() {
            let soonest = Timestamp::from_micros_since_unix_epoch(tx.timestamp.to_micros_since_unix_epoch() + 1_000_000);
            ensure_tick(db, if next > soonest { next } else { soonest });
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_ids() {
        assert_eq!(enc("steam:7656"), "steam%3A7656");
        assert_eq!(enc("a b/c"), "a%20b%2Fc");
    }

    #[test]
    fn checks_inputs() {
        assert!(valid_purr_id("system-uuid:41ce3dd79ef7a22130aa2e2c"));
        assert!(!valid_purr_id("nocolon"));
        assert!(!valid_purr_id("a: b"));
        assert!(valid_ticket("pt_rmQseIiSH8tSXu43DOzDg2i-UQ9pmUWf3x5fsdxZwGU"));
        assert!(!valid_ticket("pt_"));
        assert!(!valid_ticket("xx_abc"));
        assert!(valid_backend("https://backend.purrnet.dev"));
        assert!(valid_backend("http://127.0.0.1:47613"));
        assert!(!valid_backend("http://backend.purrnet.dev"));
        assert!(!valid_backend("https://user@evil"));
    }
}
