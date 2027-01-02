//! bwlive: Bulwark Live as a SpacetimeDB module (docs/spec/live.md).
//!
//! It holds parties, invites, queues, matches, Online Hub lounges, live
//! avatars, MMO sparring pit state, Duel Cabinets, proximity Clubs, chat and
//! fighter records, and runs the same matcher as the standalone server
//! (bwlive-core) in a scheduled reducer once a second. Clients may send game packets
//! over private SpacetimeDB views or use a separate UDP relay for punching
//! and address reflection.
//!
//! Tables holding network endpoints (`player`, `party`, `game_match`, ...) are
//! private and read only through scoped procedures (`state`, `players`,
//! `station_connect`). Public Online Hub tables (`region`, `hub_room`,
//! `hub_avatar`, `hub_spar_event`, `hub_station`, `hub_message`, `club`,
//! `club_member`, `fighter_record`) carry zero IP addresses so clients can
//! subscribe to them directly over WebSocket. Original code, ISC licence.

use bwlive_core::{
    code, drop_in,
    hub::{
        self, avatar_flag, club_policy, club_role, message_kind, spar_event, station_state, DEFAULT_REGIONS,
        DEFAULT_ROOM_CAPACITY, DEFAULT_SPAR_HP, MAX_CHAT_PER_CHANNEL, MAX_CLUB_MOTD, MAX_HERO_ID,
    },
    match_tickets, party as rules,
    records::{self, Record, SeatResult},
    Open, Playlist, Ticket as CoreTicket,
};
mod purr;
mod relay;
use relay::relay_route;
use serde_json::{json, Value};
use spacetimedb::{
    procedure, reducer, table, Identity, ProcedureContext, ReducerContext, ScheduleAt, Table, TimeDuration, Timestamp,
};
use std::collections::HashMap;
use std::net::SocketAddr;
use std::time::Duration;

/// Players are dropped this long after their last `hello`.
const TIMEOUT: Duration = Duration::from_secs(20);
/// Invites are forgotten after this long.
const INVITE_LIFE: Duration = Duration::from_secs(300);
/// Matches nobody is linked to any more are deleted after this long.
const MATCH_LIFE: Duration = Duration::from_secs(3600);
/// Short-lived sparring events are pruned after this long.
const SPAR_EVENT_LIFE: Duration = Duration::from_secs(3);
/// Overhead speech bubbles stay visible for this long.
const BUBBLE_LIFE_MICROS: i64 = 5_000_000;

#[table(accessor = operator)]
pub struct Operator {
    #[primary_key]
    pub identity: Identity,
    pub note: String,
    pub added: Timestamp,
}

#[table(accessor = player)]
pub struct Player {
    #[primary_key]
    pub identity: Identity,
    /// The id the relay server gave this player; also their id to others.
    #[unique]
    pub relay_id: u32,
    pub game: String,
    pub name: String,
    pub status: String,
    /// "ip:port" as the relay server saw it.
    pub public: String,
    pub lan: Vec<String>,
    /// Split-screen guests on this console (at most 3).
    pub guests: Vec<String>,
    pub rtt_ms: u32,
    /// 0 = not in a party.
    pub party: u32,
    /// Preferred latency region id (e.g. "na-west"), "" if unset.
    pub region_id: String,
    pub hero_id: String,
    pub color_top: u8,
    pub color_bottom: u8,
    pub last_hello: Timestamp,
}

#[table(accessor = party)]
pub struct Party {
    #[primary_key]
    #[auto_inc]
    pub id: u32,
    #[unique]
    pub code: String,
    pub game: String,
    pub leader: Identity,
    pub max: u8,
    pub flags: u8,
    pub info: String,
    /// The match the party was last put in, 0 = none.
    pub matched: u64,
}

#[table(accessor = party_member)]
pub struct PartyMember {
    #[primary_key]
    pub identity: Identity,
    #[index(btree)]
    pub party: u32,
    /// Join order; the earliest present member leads when the leader leaves.
    pub order: u64,
}

#[table(accessor = party_invite)]
pub struct Invite {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    #[index(btree)]
    pub to: Identity,
    pub from: Identity,
    pub party: u32,
    pub at: Timestamp,
}

#[table(accessor = ticket)]
pub struct Ticket {
    #[primary_key]
    pub party: u32,
    pub playlist: String,
    pub seniority: u32,
    pub since: Timestamp,
}

#[table(accessor = game_match)]
pub struct GameMatch {
    #[primary_key]
    pub id: u64,
    pub playlist: String,
    pub host: Identity,
    pub made: Timestamp,
    /// The playlist's pick: game mode id, map and settings as a JSON
    /// object (all empty when the playlist has no modes).
    pub mode: String,
    pub map: String,
    pub settings: String,
    /// A drop-in match that still takes players (its host is still in it).
    pub drop_in: bool,
    /// True for Quick Play matchmaking sets (recorded on Fighter Cards),
    /// false for casual Hub Duel Cabinet matches.
    pub recorded: bool,
}

#[table(accessor = match_seat)]
pub struct MatchSeat {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    #[index(btree)]
    pub match_id: u64,
    pub identity: Identity,
    /// 0 = the console's own player, 1-3 = its guests.
    pub slot: u8,
    pub team: u8,
}

#[table(accessor = playlist)]
pub struct PlaylistRow {
    #[primary_key]
    pub id: String,
    /// The playlist as JSON (bwlive_core::Playlist).
    pub json: String,
}

#[table(accessor = recent_pair)]
pub struct RecentPair {
    /// The two identities as hex, smaller first, joined with '|'.
    #[primary_key]
    pub key: String,
    pub at: Timestamp,
}

#[table(accessor = counter)]
pub struct Counter {
    #[primary_key]
    pub name: String,
    pub value: u64,
}

#[table(accessor = matcher_tick, scheduled(tick))]
pub struct MatcherTick {
    #[primary_key]
    #[auto_inc]
    pub scheduled_id: u64,
    pub scheduled_at: ScheduleAt,
}

// --- public Online Hub, Sparring, Cabinets, Clubs & Fighter Records tables ------
// None of these tables hold IP addresses, so clients may subscribe directly.

#[table(accessor = region, public)]
pub struct Region {
    #[primary_key]
    pub id: String,
    pub name: String,
    /// "host:port" of this region's `bwlive-server --relay-only` node ("" if default).
    pub relay_addr: String,
    /// Maps to QuakeWorld / DarkPlaces `sv_region`.
    pub master_region: u8,
}

#[table(accessor = hub_room, public)]
pub struct HubRoom {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    pub game: String,
    #[index(btree)]
    pub region_id: String,
    pub shard_index: u16,
    pub name: String,
    pub map_name: String,
    pub capacity: u16,
    pub player_count: u16,
}

#[table(accessor = hub_avatar, public)]
pub struct HubAvatar {
    #[primary_key]
    pub identity: Identity,
    pub relay_id: u32,
    #[index(btree)]
    pub room_id: u64,
    pub name: String,
    pub club_id: u64,
    pub club_tag: String,
    pub hero_id: String,
    pub color_top: u8,
    pub color_bottom: u8,
    pub pos_x: f32,
    pub pos_y: f32,
    pub pos_z: f32,
    pub yaw: f32,
    pub pitch: f32,
    pub vel_x: f32,
    pub vel_y: f32,
    pub vel_z: f32,
    pub speed: f32,
    /// Bitmask of `bwlive_core::hub::avatar_flag::*`.
    pub flags: u16,
    pub spar_hp: i16,
    pub spar_weapon: String,
    pub station_id: String,
    pub seat_idx: u8,
    pub emote: u8,
    pub bubble_text: String,
    pub bubble_until: Timestamp,
    pub updated_at: Timestamp,
}

#[table(accessor = hub_spar_event, public)]
pub struct HubSparEvent {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    #[index(btree)]
    pub room_id: u64,
    pub from_relay_id: u32,
    pub to_relay_id: u32,
    pub kind: u8,
    pub weapon: String,
    pub damage: i16,
    pub dir_x: f32,
    pub dir_y: f32,
    pub dir_z: f32,
    pub at: Timestamp,
}

#[table(accessor = hub_station, public)]
pub struct HubStation {
    /// "{room_id}:{station_id}"
    #[primary_key]
    pub key: String,
    #[index(btree)]
    pub room_id: u64,
    pub station_id: String,
    pub seat0: Option<Identity>,
    pub seat1: Option<Identity>,
    pub seat0_relay: u32,
    pub seat1_relay: u32,
    pub seat0_name: String,
    pub seat1_name: String,
    pub host_relay_id: u32,
    pub match_id: u64,
    pub state: u8,
}

#[table(accessor = hub_message, public)]
pub struct HubMessage {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    /// "room:{room_id}" or "club:{club_id}"
    #[index(btree)]
    pub channel: String,
    pub sender_relay_id: u32,
    pub sender_name: String,
    pub club_tag: String,
    pub kind: u8,
    pub text: String,
    pub sent_at: Timestamp,
}

#[table(accessor = club, public)]
pub struct Club {
    #[primary_key]
    #[auto_inc]
    pub id: u64,
    pub game: String,
    #[unique]
    pub tag: String,
    pub name: String,
    #[index(btree)]
    pub region_id: String,
    /// Optional local-scene label, e.g. "SoCal", "PNW", "London".
    pub locale: String,
    pub join_policy: u8,
    pub motd: String,
    pub owner: Identity,
    pub member_count: u32,
    pub created_at: Timestamp,
}

#[table(accessor = club_member, public)]
pub struct ClubMember {
    #[primary_key]
    pub identity: Identity,
    pub relay_id: u32,
    #[index(btree)]
    pub club_id: u64,
    pub name: String,
    pub role: u8,
    pub room_id: u64,
    pub joined_at: Timestamp,
}

#[table(accessor = fighter_record, public)]
pub struct FighterRecord {
    #[primary_key]
    pub identity: Identity,
    pub relay_id: u32,
    pub name: String,
    pub sets: u32,
    pub wins: u32,
    pub losses: u32,
    pub active_days: u32,
    /// Serialized `bwlive_core::records::Record`.
    pub json: String,
}

// --- helpers ------------------------------------------------------------------

type R = Result<(), String>;

fn since(now: Timestamp, then: Timestamp) -> Duration {
    now.duration_since(then).unwrap_or_default()
}

fn next(ctx: &ReducerContext, name: &str) -> u64 {
    let v = ctx.db.counter().name().find(name.to_string()).map(|c| c.value).unwrap_or(0) + 1;
    let row = Counter { name: name.into(), value: v };
    if v == 1 {
        ctx.db.counter().insert(row);
    } else {
        ctx.db.counter().name().update(row);
    }
    v
}

fn me(ctx: &ReducerContext) -> Result<Player, String> {
    ctx.db.player().identity().find(ctx.sender()).ok_or_else(|| "say hello first".to_string())
}

fn is_operator(ctx: &ReducerContext) -> bool {
    ctx.db.operator().identity().find(ctx.sender()).is_some()
}

fn pair_key(a: Identity, b: Identity) -> String {
    let (x, y) = (a.to_hex().to_string(), b.to_hex().to_string());
    if x < y { format!("{x}|{y}") } else { format!("{y}|{x}") }
}

fn playlists(db: &spacetimedb::Local) -> Vec<Playlist> {
    let mut v: Vec<Playlist> = db.playlist().iter().filter_map(|r| Playlist::from_json(&r.json).ok()).collect();
    v.sort_by(|a, b| a.id.cmp(&b.id));
    v
}

fn members_of(db: &spacetimedb::Local, party: u32) -> Vec<PartyMember> {
    let mut m: Vec<PartyMember> = db.party_member().party().filter(&party).collect();
    m.sort_by_key(|m| m.order);
    m
}

/// Local players on a console: its own player plus guests.
fn locals(db: &spacetimedb::Local, who: Identity) -> usize {
    db.player().identity().find(who).map(|p| 1 + p.guests.len()).unwrap_or(0)
}

/// Players in a party, counting split-screen guests.
fn seats(db: &spacetimedb::Local, party: u32) -> usize {
    db.party_member().party().filter(&party).map(|m| locals(db, m.identity)).sum()
}

fn cancel_ticket(ctx: &ReducerContext, party: u32) {
    ctx.db.ticket().party().delete(party);
}

/// Takes the caller (or anyone) out of their party; the party ends when empty.
fn leave(ctx: &ReducerContext, who: Identity) {
    let Some(mut p) = ctx.db.player().identity().find(who) else { return };
    let pid = p.party;
    if pid == 0 {
        return;
    }
    p.party = 0;
    ctx.db.player().identity().update(p);
    ctx.db.party_member().identity().delete(who);
    let rest = members_of(&ctx.db, pid);
    cancel_ticket(ctx, pid);
    if rest.is_empty() {
        ctx.db.party().id().delete(pid);
        let stale: Vec<u64> = ctx.db.party_invite().iter().filter(|i| i.party == pid).map(|i| i.id).collect();
        for id in stale {
            ctx.db.party_invite().id().delete(id);
        }
        return;
    }
    if let Some(mut pt) = ctx.db.party().id().find(pid) {
        if pt.leader == who {
            let order: Vec<(Identity, u64)> = rest.iter().map(|m| (m.identity, m.order)).collect();
            pt.leader = rules::next_leader(&order).unwrap();
            ctx.db.party().id().update(pt);
        }
    }
}

fn new_party(ctx: &ReducerContext, me: &Player, max: u8, flags: u8, info: &str) -> u32 {
    leave(ctx, me.identity);
    let code = loop {
        let c = code::from_bits(ctx.random::<u64>());
        if ctx.db.party().code().find(c.clone()).is_none() {
            break c;
        }
    };
    let pt = ctx.db.party().insert(Party {
        id: 0,
        code,
        game: me.game.clone(),
        leader: me.identity,
        max: rules::clamp_max(max),
        flags,
        info: rules::clip(info, rules::MAX_INFO),
        matched: 0,
    });
    let order = next(ctx, "join");
    ctx.db.party_member().insert(PartyMember { identity: me.identity, party: pt.id, order });
    let mut p = ctx.db.player().identity().find(me.identity).unwrap();
    p.party = pt.id;
    ctx.db.player().identity().update(p);
    pt.id
}

fn hub_release_stations(ctx: &ReducerContext, who: Identity) {
    let mine: Vec<HubStation> = ctx
        .db
        .hub_station()
        .iter()
        .filter(|s| s.seat0 == Some(who) || s.seat1 == Some(who))
        .collect();
    for mut st in mine {
        if st.seat0 == Some(who) {
            st.seat0 = None;
            st.seat0_relay = 0;
            st.seat0_name.clear();
        }
        if st.seat1 == Some(who) {
            st.seat1 = None;
            st.seat1_relay = 0;
            st.seat1_name.clear();
        }
        match (st.seat0.is_some(), st.seat1.is_some()) {
            (false, false) => {
                ctx.db.hub_station().key().delete(st.key);
            }
            (true, false) | (false, true) => {
                st.match_id = 0;
                st.host_relay_id = 0;
                st.state = station_state::WAITING;
                ctx.db.hub_station().key().update(st);
            }
            (true, true) => {
                ctx.db.hub_station().key().update(st);
            }
        }
    }
}

fn hub_leave_internal(ctx: &ReducerContext, who: Identity) {
    hub_release_stations(ctx, who);
    if let Some(av) = ctx.db.hub_avatar().identity().find(who) {
        let rid = av.room_id;
        ctx.db.hub_avatar().identity().delete(who);
        if let Some(mut rm) = ctx.db.hub_room().id().find(rid) {
            rm.player_count = rm.player_count.saturating_sub(1);
            ctx.db.hub_room().id().update(rm);
        }
    }
    if let Some(mut cm) = ctx.db.club_member().identity().find(who) {
        if cm.room_id != 0 {
            cm.room_id = 0;
            ctx.db.club_member().identity().update(cm);
        }
    }
}

fn hub_set_flag(ctx: &ReducerContext, who: Identity, flag: u16, on: bool) {
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(who) {
        if on {
            av.flags |= flag;
        } else {
            av.flags &= !flag;
        }
        ctx.db.hub_avatar().identity().update(av);
    }
}

fn hub_player_club(db: &spacetimedb::Local, who: Identity) -> (u64, String) {
    let Some(m) = db.club_member().identity().find(who) else { return (0, String::new()) };
    match db.club().id().find(m.club_id) {
        Some(c) => (c.id, c.tag),
        None => (0, String::new()),
    }
}

fn drop_player(ctx: &ReducerContext, who: Identity) {
    relay::clear(ctx, who);
    hub_leave_internal(ctx, who);
    leave(ctx, who);
    ctx.db.player().identity().delete(who);
    let stale: Vec<u64> = ctx.db.party_invite().iter().filter(|i| i.to == who || i.from == who).map(|i| i.id).collect();
    for id in stale {
        ctx.db.party_invite().id().delete(id);
    }
}

fn check_addr(s: &str) -> Result<String, String> {
    s.parse::<SocketAddr>().map(|a| a.to_string()).map_err(|_| format!("bad address {s:?}"))
}

// --- lifecycle ------------------------------------------------------------------

#[reducer(init)]
pub fn init(ctx: &ReducerContext) {
    ctx.db.operator().insert(Operator { identity: ctx.sender(), note: "publisher".into(), added: ctx.timestamp });
    for pl in Playlist::defaults() {
        let json = serde_json::to_string(&pl).unwrap();
        ctx.db.playlist().insert(PlaylistRow { id: pl.id, json });
    }
    for r in DEFAULT_REGIONS {
        ctx.db.region().insert(Region {
            id: r.id.into(),
            name: r.name.into(),
            relay_addr: String::new(),
            master_region: r.master_region,
        });
    }
    ctx.db.matcher_tick().insert(MatcherTick {
        scheduled_id: 0,
        scheduled_at: TimeDuration::from_micros(1_000_000).into(),
    });
}

// --- player reducers ------------------------------------------------------------

/// Registers or refreshes the caller. Call it every 5 s (it is the
/// keepalive). Pass zero and an empty address for SpacetimeDB transport.
/// For UDP, `relay_id` and `public` come from the relay server's
/// `welcome`; `lan` is the client's own LAN endpoints; `guests` names the
/// console's split-screen guests. A change in guests restarts any search.
#[reducer]
pub fn hello(
    ctx: &ReducerContext,
    game: String,
    name: String,
    relay_id: u32,
    public: String,
    lan: Vec<String>,
    guests: Vec<String>,
) -> R {
    let guests: Vec<String> = guests.iter().take(bwlive_core::wire::MAX_GUESTS).map(|g| rules::clean_name(g)).collect();
    let (relay_id, public, lan) = if relay_id == 0 && public.is_empty() {
        (relay::register(ctx), String::new(), Vec::new())
    } else {
        if relay_id == 0 || ctx.db.relay_route().identity().find(ctx.sender()).is_some() {
            return Err("disconnect before changing transports".into());
        }
        let lan = lan.iter().take(4).map(|a| check_addr(a)).collect::<Result<Vec<_>, _>>()?;
        (relay_id, check_addr(&public)?, lan)
    };
    if let Some(other) = ctx.db.player().relay_id().find(relay_id) {
        if other.identity != ctx.sender() {
            if since(ctx.timestamp, other.last_hello) < TIMEOUT {
                return Err("that relay_id belongs to someone else".into());
            }
            drop_player(ctx, other.identity);
        }
    }
    let game = rules::clip(&game, 32);
    let name = rules::clean_name(&name);
    match ctx.db.player().identity().find(ctx.sender()) {
        Some(mut p) => {
            if p.game != game {
                hub_leave_internal(ctx, p.identity);
                leave(ctx, p.identity);
                p = ctx.db.player().identity().find(ctx.sender()).unwrap();
            }
            p.game = game;
            p.name = name.clone();
            p.relay_id = relay_id;
            p.public = public;
            p.lan = lan;
            if p.guests != guests && p.party != 0 {
                cancel_ticket(ctx, p.party);
            }
            p.guests = guests;
            p.last_hello = ctx.timestamp;
            ctx.db.player().identity().update(p);
        }
        None => {
            ctx.db.player().insert(Player {
                identity: ctx.sender(),
                relay_id,
                game,
                name: name.clone(),
                status: String::new(),
                public,
                lan,
                guests,
                rtt_ms: 0,
                party: 0,
                region_id: String::new(),
                hero_id: String::new(),
                color_top: 0,
                color_bottom: 0,
                last_hello: ctx.timestamp,
            });
        }
    }
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(ctx.sender()) {
        av.relay_id = relay_id;
        av.name = name.clone();
        ctx.db.hub_avatar().identity().update(av);
    }
    if let Some(mut cm) = ctx.db.club_member().identity().find(ctx.sender()) {
        cm.relay_id = relay_id;
        cm.name = name.clone();
        ctx.db.club_member().identity().update(cm);
    }
    if let Some(mut fr) = ctx.db.fighter_record().identity().find(ctx.sender()) {
        fr.relay_id = relay_id;
        fr.name = name;
        ctx.db.fighter_record().identity().update(fr);
    }
    purr::touch_profile(ctx, ctx.sender(), relay_id);
    Ok(())
}

#[reducer]
pub fn bye(ctx: &ReducerContext) {
    drop_player(ctx, ctx.sender());
}

#[reducer]
pub fn set_status(ctx: &ReducerContext, status: String) -> R {
    let mut p = me(ctx)?;
    p.status = rules::clip(&status, rules::MAX_STATUS);
    ctx.db.player().identity().update(p);
    Ok(())
}

/// The client's own hello-to-welcome round trip to the relay, in ms.
#[reducer]
pub fn set_rtt(ctx: &ReducerContext, ms: u32) -> R {
    let mut p = me(ctx)?;
    p.rtt_ms = ms.min(5000);
    ctx.db.player().identity().update(p);
    Ok(())
}

// --- parties --------------------------------------------------------------------

#[reducer]
pub fn party_create(ctx: &ReducerContext, max: u8, flags: u8, info: String) -> R {
    let p = me(ctx)?;
    new_party(ctx, &p, max, flags, &info);
    Ok(())
}

#[reducer]
pub fn party_join(ctx: &ReducerContext, code: String) -> R {
    let p = me(ctx)?;
    let code = code::normalize(&code).ok_or("no such room code")?;
    let pt = ctx.db.party().code().find(code).ok_or("no such room code")?;
    if p.party == pt.id {
        return Ok(());
    }
    if pt.game != p.game {
        return Err("no such room code".into());
    }
    let invite = ctx.db.party_invite().to().filter(&p.identity).find(|i| i.party == pt.id);
    if pt.flags & rules::FLAG_JOINABLE == 0 && invite.is_none() {
        return Err("that party is invite-only".into());
    }
    if seats(&ctx.db, pt.id) + 1 + p.guests.len() > pt.max as usize {
        return Err("party full".into());
    }
    if let Some(i) = invite {
        ctx.db.party_invite().id().delete(i.id);
    }
    leave(ctx, p.identity);
    let order = next(ctx, "join");
    ctx.db.party_member().insert(PartyMember { identity: p.identity, party: pt.id, order });
    let mut p = ctx.db.player().identity().find(p.identity).unwrap();
    p.party = pt.id;
    ctx.db.player().identity().update(p);
    cancel_ticket(ctx, pt.id);
    Ok(())
}

#[reducer]
pub fn party_leave(ctx: &ReducerContext) -> R {
    me(ctx)?;
    leave(ctx, ctx.sender());
    Ok(())
}

#[reducer]
pub fn party_set(ctx: &ReducerContext, flags: u8, info: String) -> R {
    let p = me(ctx)?;
    let mut pt = ctx.db.party().id().find(p.party).ok_or("not in a party")?;
    if pt.leader != p.identity {
        return Err("only the party leader can do that".into());
    }
    pt.flags = flags;
    pt.info = rules::clip(&info, rules::MAX_INFO);
    ctx.db.party().id().update(pt);
    Ok(())
}

/// Invites a player by their id (relay_id).
#[reducer]
pub fn invite(ctx: &ReducerContext, player: u32) -> R {
    let p = me(ctx)?;
    if p.party == 0 {
        return Err("create a party first".into());
    }
    let target = ctx.db.player().relay_id().find(player).filter(|t| t.game == p.game && t.identity != p.identity);
    let target = target.ok_or("no such player")?;
    if ctx.db.party_invite().to().filter(&target.identity).any(|i| i.party == p.party) {
        return Ok(());
    }
    ctx.db.party_invite().insert(Invite { id: 0, to: target.identity, from: p.identity, party: p.party, at: ctx.timestamp });
    Ok(())
}

// --- queue ----------------------------------------------------------------------

#[reducer]
pub fn queue(ctx: &ReducerContext, playlist: String, seniority: u32) -> R {
    let p = me(ctx)?;
    let pl = playlists(&ctx.db)
        .into_iter()
        .find(|x| x.id == playlist && (x.game.is_empty() || x.game == p.game))
        .ok_or("no such playlist")?;
    let pid = if p.party == 0 { new_party(ctx, &p, pl.team_size.max(2), 0, "") } else { p.party };
    let mut pt = ctx.db.party().id().find(pid).unwrap();
    if pt.leader != p.identity {
        return Err("only the party leader can search".into());
    }
    if seats(&ctx.db, pid) > pl.team_size as usize {
        return Err("party too big for that playlist".into());
    }
    let eff_seniority = if seniority > 0 {
        seniority
    } else {
        let members = members_of(&ctx.db, pid);
        let sum: u32 = members
            .iter()
            .map(|m| ctx.db.fighter_record().identity().find(m.identity).map(|r| r.active_days).unwrap_or(0))
            .sum();
        if members.is_empty() { 0 } else { sum / members.len() as u32 }
    };
    cancel_ticket(ctx, pid);
    ctx.db.ticket().insert(Ticket { party: pid, playlist: pl.id, seniority: eff_seniority, since: ctx.timestamp });
    pt.matched = 0;
    ctx.db.party().id().update(pt);
    for m in members_of(&ctx.db, pid) {
        hub_set_flag(ctx, m.identity, avatar_flag::QUEUED, true);
    }
    Ok(())
}

#[reducer]
pub fn queue_cancel(ctx: &ReducerContext) -> R {
    let p = me(ctx)?;
    cancel_ticket(ctx, p.party);
    for m in members_of(&ctx.db, p.party) {
        hub_set_flag(ctx, m.identity, avatar_flag::QUEUED, false);
    }
    Ok(())
}

#[reducer]
pub fn match_left(ctx: &ReducerContext, match_id: u64) -> R {
    let p = me(ctx)?;
    if let Some(mut pt) = ctx.db.party().id().find(p.party) {
        if pt.matched == match_id {
            pt.matched = 0;
            ctx.db.party().id().update(pt);
        }
    }
    hub_set_flag(ctx, p.identity, avatar_flag::IN_MATCH | avatar_flag::SEATED, false);
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(p.identity) {
        if !av.station_id.is_empty() {
            av.station_id.clear();
            av.seat_idx = 0;
            ctx.db.hub_avatar().identity().update(av);
        }
    }
    let stations: Vec<HubStation> = ctx.db.hub_station().iter().filter(|s| s.match_id == match_id).collect();
    for st in stations {
        if st.seat0 == Some(p.identity) || st.seat1 == Some(p.identity) {
            hub_release_stations(ctx, p.identity);
            break;
        }
    }
    Ok(())
}

// --- operators ------------------------------------------------------------------

#[reducer]
pub fn add_playlist(ctx: &ReducerContext, json: String) -> R {
    if !is_operator(ctx) {
        return Err("operators only".into());
    }
    let pl = Playlist::from_json(&json)?;
    let row = PlaylistRow { id: pl.id.clone(), json: serde_json::to_string(&pl).unwrap() };
    if ctx.db.playlist().id().find(pl.id.clone()).is_some() {
        ctx.db.playlist().id().update(row);
    } else {
        ctx.db.playlist().insert(row);
    }
    Ok(())
}

#[reducer]
pub fn remove_playlist(ctx: &ReducerContext, id: String) -> R {
    if !is_operator(ctx) {
        return Err("operators only".into());
    }
    let gone: Vec<u32> = ctx.db.ticket().iter().filter(|t| t.playlist == id).map(|t| t.party).collect();
    for p in gone {
        cancel_ticket(ctx, p);
    }
    ctx.db.playlist().id().delete(id);
    Ok(())
}

#[reducer]
pub fn set_region(ctx: &ReducerContext, id: String, name: String, relay_addr: String, master_region: u8) -> R {
    if !is_operator(ctx) {
        return Err("operators only".into());
    }
    let id = hub::clean_ident(&id, 24);
    if id.is_empty() {
        return Err("invalid region id".into());
    }
    let name = rules::clip(name.trim(), 48);
    let relay_addr = rules::clip(relay_addr.trim(), 128);
    let row = Region { id: id.clone(), name, relay_addr, master_region };
    if ctx.db.region().id().find(id).is_some() {
        ctx.db.region().id().update(row);
    } else {
        ctx.db.region().insert(row);
    }
    Ok(())
}

#[reducer]
pub fn add_operator(ctx: &ReducerContext, identity: Identity, note: String) -> R {
    if !is_operator(ctx) {
        return Err("operators only".into());
    }
    if ctx.db.operator().identity().find(identity).is_none() {
        ctx.db.operator().insert(Operator { identity, note, added: ctx.timestamp });
    }
    Ok(())
}

// --- the matcher ----------------------------------------------------------------

#[reducer]
pub fn tick(ctx: &ReducerContext, _arg: MatcherTick) -> R {
    if ctx.sender() != ctx.database_identity() {
        return Err("the matcher runs on its own".into());
    }
    let now = ctx.timestamp;

    let stale: Vec<Identity> =
        ctx.db.player().iter().filter(|p| since(now, p.last_hello) > TIMEOUT).map(|p| p.identity).collect();
    for who in stale {
        drop_player(ctx, who);
    }
    let old: Vec<u64> = ctx.db.party_invite().iter().filter(|i| since(now, i.at) > INVITE_LIFE).map(|i| i.id).collect();
    for id in old {
        ctx.db.party_invite().id().delete(id);
    }
    let old_spar: Vec<u64> =
        ctx.db.hub_spar_event().iter().filter(|e| since(now, e.at) > SPAR_EVENT_LIFE).map(|e| e.id).collect();
    for id in old_spar {
        ctx.db.hub_spar_event().id().delete(id);
    }
    let expired_bubbles: Vec<HubAvatar> = ctx
        .db
        .hub_avatar()
        .iter()
        .filter(|a| !a.bubble_text.is_empty() && now >= a.bubble_until)
        .collect();
    for mut av in expired_bubbles {
        av.bubble_text.clear();
        av.emote = 0;
        ctx.db.hub_avatar().identity().update(av);
    }
    let pls = playlists(&ctx.db);
    let window = pls.iter().map(|p| p.avoid_rematch_minutes).max().unwrap_or(0) as u64 * 60;
    let old: Vec<String> =
        ctx.db.recent_pair().iter().filter(|r| since(now, r.at).as_secs() >= window).map(|r| r.key).collect();
    for k in old {
        ctx.db.recent_pair().key().delete(k);
    }
    let linked: Vec<u64> = ctx.db.party().iter().map(|p| p.matched).collect();
    let old: Vec<u64> = ctx
        .db
        .game_match()
        .iter()
        .filter(|m| since(now, m.made) > MATCH_LIFE && !linked.contains(&m.id))
        .map(|m| m.id)
        .collect();
    for id in old {
        let seats: Vec<u64> = ctx.db.match_seat().match_id().filter(&id).map(|s| s.id).collect();
        for s in seats {
            ctx.db.match_seat().id().delete(s);
        }
        ctx.db.game_match().id().delete(id);
    }

    tidy_drop_in(ctx);
    for pl in pls {
        run_matcher(ctx, &pl);
    }
    Ok(())
}

/// Frees the seats of players who left a drop-in match, and stops taking
/// players into one whose host has left.
fn tidy_drop_in(ctx: &ReducerContext) {
    let in_match = |who: Identity, id: u64| {
        ctx.db
            .player()
            .identity()
            .find(who)
            .and_then(|p| ctx.db.party().id().find(p.party))
            .is_some_and(|pt| pt.matched == id)
    };
    let running: Vec<GameMatch> = ctx.db.game_match().iter().filter(|m| m.drop_in).collect();
    for mut m in running {
        if !in_match(m.host, m.id) {
            m.drop_in = false;
            ctx.db.game_match().id().update(m);
            continue;
        }
        let gone: Vec<u64> =
            ctx.db.match_seat().match_id().filter(&m.id).filter(|s| !in_match(s.identity, m.id)).map(|s| s.id).collect();
        for s in gone {
            ctx.db.match_seat().id().delete(s);
        }
    }
}

fn alloc_match_id(ctx: &ReducerContext) -> u64 {
    loop {
        let id = ctx.random::<u64>() >> 11; // fits a JSON number exactly
        if id != 0 && ctx.db.game_match().id().find(id).is_none() {
            return id;
        }
    }
}

fn run_matcher(ctx: &ReducerContext, pl: &Playlist) {
    let now = ctx.timestamp;
    let mut who: Vec<Identity> = Vec::new();
    let mut slot_of: Vec<u8> = Vec::new();
    let mut parties: Vec<u32> = Vec::new();
    let mut tickets: Vec<CoreTicket> = Vec::new();
    for t in ctx.db.ticket().iter().filter(|t| t.playlist == pl.id) {
        let Some(pt) = ctx.db.party().id().find(t.party) else { continue };
        let mut members = members_of(&ctx.db, t.party);
        members.sort_by_key(|m| (m.identity != pt.leader, m.order));
        let mut nums = Vec::new();
        let mut rtt = 0;
        for m in &members {
            let Some(p) = ctx.db.player().identity().find(m.identity) else { continue };
            rtt = rtt.max(p.rtt_ms);
            for slot in 0..=p.guests.len() {
                nums.push(who.len() as u64);
                who.push(m.identity);
                slot_of.push(slot as u8);
            }
        }
        parties.push(t.party);
        tickets.push(CoreTicket {
            key: t.party as u64,
            members: nums,
            seniority: t.seniority,
            rtt_ms: rtt,
            waited: since(now, t.since).as_secs() as u32,
        });
    }
    if tickets.len() < 1 {
        return;
    }
    if pl.drop_in {
        let running: Vec<GameMatch> = ctx.db.game_match().iter().filter(|m| m.drop_in && m.playlist == pl.id).collect();
        let open: Vec<Open> = running
            .iter()
            .map(|m| Open {
                key: m.id,
                free: (pl.team_size as usize).saturating_sub(ctx.db.match_seat().match_id().filter(&m.id).count()),
                rtt_ms: ctx.db.player().identity().find(m.host).map(|p| p.rtt_ms).unwrap_or(0),
            })
            .collect();
        let joins = drop_in(pl, &tickets, &open);
        for &(ti, oi) in &joins {
            let mid = running[oi].id;
            for &m in &tickets[ti].members {
                let (identity, slot) = (who[m as usize], slot_of[m as usize]);
                ctx.db.match_seat().insert(MatchSeat { id: 0, match_id: mid, identity, slot, team: 0 });
                hub_set_flag(ctx, identity, avatar_flag::QUEUED, false);
                hub_set_flag(ctx, identity, avatar_flag::IN_MATCH, true);
            }
            let pid = parties[ti];
            cancel_ticket(ctx, pid);
            if let Some(mut pt) = ctx.db.party().id().find(pid) {
                pt.matched = mid;
                ctx.db.party().id().update(pt);
            }
            log::info!("party {pid} dropped into match {mid}");
        }
        let joined: Vec<usize> = joins.into_iter().map(|(t, _)| t).collect();
        let keep: Vec<bool> = (0..tickets.len()).map(|i| !joined.contains(&i)).collect();
        let mut k = keep.iter();
        tickets.retain(|_| *k.next().unwrap());
        let mut k = keep.iter();
        parties.retain(|_| *k.next().unwrap());
        if tickets.is_empty() {
            return;
        }
    }
    let window = Duration::from_secs(pl.avoid_rematch_minutes as u64 * 60);
    let recent: HashMap<String, Timestamp> = ctx.db.recent_pair().iter().map(|r| (r.key, r.at)).collect();
    let was_recent = |a: u64, b: u64| {
        recent.get(&pair_key(who[a as usize], who[b as usize])).is_some_and(|at| since(now, *at) < window)
    };
    let formed = match_tickets(pl, &tickets, &was_recent);

    for f in formed {
        let id = alloc_match_id(ctx);
        let last = ctx
            .db
            .game_match()
            .iter()
            .filter(|m| m.playlist == pl.id)
            .max_by_key(|m| m.made)
            .map(|m| (m.mode, m.map));
        let pick = pl.pick(ctx.random::<u64>(), last.as_ref().map(|(a, b)| (a.as_str(), b.as_str())));
        let settings: serde_json::Map<String, Value> =
            pick.settings.into_iter().map(|(k, v)| (k, Value::String(v))).collect();
        ctx.db.game_match().insert(GameMatch {
            id,
            playlist: pl.id.clone(),
            host: who[f.host as usize],
            made: now,
            mode: pick.mode,
            map: pick.map,
            settings: Value::Object(settings).to_string(),
            drop_in: pl.drop_in,
            recorded: true,
        });
        for (m, team) in &f.seats {
            let (identity, slot) = (who[*m as usize], slot_of[*m as usize]);
            ctx.db.match_seat().insert(MatchSeat { id: 0, match_id: id, identity, slot, team: *team });
            hub_set_flag(ctx, identity, avatar_flag::QUEUED, false);
            hub_set_flag(ctx, identity, avatar_flag::IN_MATCH, true);
        }
        for (i, &ti) in f.tickets.iter().enumerate() {
            for &tj in &f.tickets[i + 1..] {
                for &a in tickets[ti].members.iter().filter(|&&m| slot_of[m as usize] == 0) {
                    for &b in tickets[tj].members.iter().filter(|&&m| slot_of[m as usize] == 0) {
                        let key = pair_key(who[a as usize], who[b as usize]);
                        if ctx.db.recent_pair().key().find(key.clone()).is_some() {
                            ctx.db.recent_pair().key().update(RecentPair { key, at: now });
                        } else {
                            ctx.db.recent_pair().insert(RecentPair { key, at: now });
                        }
                    }
                }
            }
        }
        for &ti in &f.tickets {
            let pid = parties[ti];
            cancel_ticket(ctx, pid);
            if let Some(mut pt) = ctx.db.party().id().find(pid) {
                pt.matched = id;
                ctx.db.party().id().update(pt);
            }
        }
        log::info!("match {id} on {} with {} players", pl.id, f.seats.len());
    }
}

// --- Online Hub reducers (avatar lounge, sparring pit, duel cabinets, chat) -----

fn hub_enter_room(ctx: &ReducerContext, p: &Player, room_id: u64, hero_id: &str, color_top: u8, color_bottom: u8) -> R {
    let mut rm = ctx.db.hub_room().id().find(room_id).ok_or("no such hub room")?;
    if rm.game != p.game {
        return Err("that hub room is for another game".into());
    }
    let already_here = ctx.db.hub_avatar().identity().find(p.identity).is_some_and(|a| a.room_id == room_id);
    if !already_here && rm.player_count >= rm.capacity {
        return Err("hub room is full".into());
    }
    let room_region = rm.region_id.clone();
    let hero = if hero_id.is_empty() { p.hero_id.clone() } else { hub::clean_ident(hero_id, MAX_HERO_ID) };
    let (club_id, club_tag) = hub_player_club(&ctx.db, p.identity);
    let queued = p.party != 0 && ctx.db.ticket().party().find(p.party).is_some();

    if !already_here {
        hub_leave_internal(ctx, p.identity);
        rm = ctx.db.hub_room().id().find(room_id).unwrap();
        rm.player_count = rm.player_count.saturating_add(1);
        ctx.db.hub_room().id().update(rm);
    }

    let mut flags: u16 = 0;
    if queued {
        flags |= avatar_flag::QUEUED;
    }
    let av = HubAvatar {
        identity: p.identity,
        relay_id: p.relay_id,
        room_id,
        name: p.name.clone(),
        club_id,
        club_tag,
        hero_id: hero.clone(),
        color_top,
        color_bottom,
        pos_x: 0.0,
        pos_y: 0.0,
        pos_z: 32.0,
        yaw: 0.0,
        pitch: 0.0,
        vel_x: 0.0,
        vel_y: 0.0,
        vel_z: 0.0,
        speed: 0.0,
        flags,
        spar_hp: DEFAULT_SPAR_HP,
        spar_weapon: String::new(),
        station_id: String::new(),
        seat_idx: 0,
        emote: 0,
        bubble_text: String::new(),
        bubble_until: ctx.timestamp,
        updated_at: ctx.timestamp,
    };
    if ctx.db.hub_avatar().identity().find(p.identity).is_some() {
        ctx.db.hub_avatar().identity().update(av);
    } else {
        ctx.db.hub_avatar().insert(av);
    }

    let mut pl = ctx.db.player().identity().find(p.identity).unwrap();
    pl.region_id = room_region;
    pl.hero_id = hero;
    pl.color_top = color_top;
    pl.color_bottom = color_bottom;
    ctx.db.player().identity().update(pl);

    if let Some(mut cm) = ctx.db.club_member().identity().find(p.identity) {
        if cm.room_id != room_id {
            cm.room_id = room_id;
            ctx.db.club_member().identity().update(cm);
        }
    }
    Ok(())
}

/// Joins an open shard in `region_id` (creating shard N+1 if all are full).
#[reducer]
pub fn hub_join_region(
    ctx: &ReducerContext,
    region_id: String,
    hero_id: String,
    color_top: u8,
    color_bottom: u8,
) -> R {
    let p = me(ctx)?;
    let reg = ctx
        .db
        .region()
        .id()
        .find(region_id)
        .or_else(|| ctx.db.region().iter().next())
        .ok_or("no regions configured")?;

    let mut shards: Vec<HubRoom> = ctx
        .db
        .hub_room()
        .region_id()
        .filter(&reg.id)
        .filter(|r| r.game == p.game)
        .collect();
    shards.sort_by_key(|r| r.shard_index);

    let target_id = if let Some(open) = shards.iter().find(|r| r.player_count < r.capacity) {
        open.id
    } else {
        let next_idx = shards.last().map(|r| r.shard_index + 1).unwrap_or(1);
        let rm = ctx.db.hub_room().insert(HubRoom {
            id: 0,
            game: p.game.clone(),
            region_id: reg.id.clone(),
            shard_index: next_idx,
            name: format!("{} #{next_idx}", reg.name),
            map_name: "hub_lounge".into(),
            capacity: DEFAULT_ROOM_CAPACITY,
            player_count: 0,
        });
        rm.id
    };
    hub_enter_room(ctx, &p, target_id, &hero_id, color_top, color_bottom)
}

/// Joins a specific hub room/shard (region switcher or "Warp to Clubmate's Shard").
#[reducer]
pub fn hub_join_room(ctx: &ReducerContext, room_id: u64, hero_id: String, color_top: u8, color_bottom: u8) -> R {
    let p = me(ctx)?;
    hub_enter_room(ctx, &p, room_id, &hero_id, color_top, color_bottom)
}

#[reducer]
pub fn hub_leave(ctx: &ReducerContext) -> R {
    let p = me(ctx)?;
    hub_leave_internal(ctx, p.identity);
    Ok(())
}

/// Client transform + sparring-zone update (~10 Hz while moving).
#[reducer]
pub fn hub_move(
    ctx: &ReducerContext,
    pos_x: f32,
    pos_y: f32,
    pos_z: f32,
    yaw: f32,
    pitch: f32,
    vel_x: f32,
    vel_y: f32,
    vel_z: f32,
    speed: f32,
    flags: u16,
    spar_weapon: String,
) -> R {
    let p = me(ctx)?;
    let mut av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    let client_mask = avatar_flag::CROUCH | avatar_flag::AIR | avatar_flag::SPARRING;
    let server_bits = av.flags & !client_mask;
    let entering_spar = (flags & avatar_flag::SPARRING != 0) && (av.flags & avatar_flag::SPARRING == 0);
    av.pos_x = pos_x;
    av.pos_y = pos_y;
    av.pos_z = pos_z;
    av.yaw = yaw;
    av.pitch = pitch;
    av.vel_x = vel_x;
    av.vel_y = vel_y;
    av.vel_z = vel_z;
    av.speed = speed.max(0.0);
    av.flags = server_bits | (flags & client_mask);
    if entering_spar {
        av.spar_hp = DEFAULT_SPAR_HP;
    }
    av.spar_weapon = hub::clean_ident(&spar_weapon, 32);
    av.updated_at = ctx.timestamp;
    ctx.db.hub_avatar().identity().update(av);
    Ok(())
}

#[reducer]
pub fn hub_set_appearance(ctx: &ReducerContext, hero_id: String, color_top: u8, color_bottom: u8) -> R {
    let mut p = me(ctx)?;
    let hero = hub::clean_ident(&hero_id, MAX_HERO_ID);
    p.hero_id = hero.clone();
    p.color_top = color_top;
    p.color_bottom = color_bottom;
    ctx.db.player().identity().update(p);
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(ctx.sender()) {
        av.hero_id = hero;
        av.color_top = color_top;
        av.color_bottom = color_bottom;
        ctx.db.hub_avatar().identity().update(av);
    }
    Ok(())
}

#[reducer]
pub fn hub_emote(ctx: &ReducerContext, emote_id: u8, stamp_text: String) -> R {
    let p = me(ctx)?;
    let mut av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    av.emote = emote_id;
    let until = Timestamp::from_micros_since_unix_epoch(ctx.timestamp.to_micros_since_unix_epoch() + BUBBLE_LIFE_MICROS);
    if let Some(clean) = hub::clean_chat(&stamp_text) {
        av.bubble_text = clean.clone();
        av.bubble_until = until;
        let chan = hub::room_channel(av.room_id);
        post_hub_message(ctx, &chan, p.relay_id, &p.name, &av.club_tag, message_kind::STAMP, clean);
    } else {
        av.bubble_until = until;
    }
    ctx.db.hub_avatar().identity().update(av);
    Ok(())
}

fn post_hub_message(
    ctx: &ReducerContext,
    channel: &str,
    sender_relay_id: u32,
    sender_name: &str,
    club_tag: &str,
    kind: u8,
    text: String,
) {
    ctx.db.hub_message().insert(HubMessage {
        id: 0,
        channel: channel.into(),
        sender_relay_id,
        sender_name: sender_name.into(),
        club_tag: club_tag.into(),
        kind,
        text,
        sent_at: ctx.timestamp,
    });
    let mut msgs: Vec<u64> = ctx.db.hub_message().channel().filter(&channel.to_string()).map(|m| m.id).collect();
    if msgs.len() > MAX_CHAT_PER_CHANNEL {
        msgs.sort();
        let excess = msgs.len() - MAX_CHAT_PER_CHANNEL;
        for id in msgs.into_iter().take(excess) {
            ctx.db.hub_message().id().delete(id);
        }
    }
}

/// Posts chat to `"room:<my_room>"` or `"club:<my_club>"`. Room chat also sets
/// a 5 s overhead speech bubble on the caller's hub avatar.
#[reducer]
pub fn hub_chat(ctx: &ReducerContext, channel: String, kind: u8, text: String) -> R {
    let p = me(ctx)?;
    let text = hub::clean_chat(&text).ok_or("empty message")?;
    let (club_id, club_tag) = hub_player_club(&ctx.db, p.identity);

    if let Some(rest) = channel.strip_prefix("room:") {
        let rid: u64 = rest.parse().map_err(|_| "bad room channel")?;
        let mut av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
        if av.room_id != rid {
            return Err("you are not in that hub room".into());
        }
        av.bubble_text = text.clone();
        av.bubble_until =
            Timestamp::from_micros_since_unix_epoch(ctx.timestamp.to_micros_since_unix_epoch() + BUBBLE_LIFE_MICROS);
        ctx.db.hub_avatar().identity().update(av);
        post_hub_message(ctx, &channel, p.relay_id, &p.name, &club_tag, kind, text);
        return Ok(());
    }
    if let Some(rest) = channel.strip_prefix("club:") {
        let cid: u64 = rest.parse().map_err(|_| "bad club channel")?;
        if club_id == 0 || club_id != cid {
            return Err("you are not in that club".into());
        }
        post_hub_message(ctx, &channel, p.relay_id, &p.name, &club_tag, kind, text);
        return Ok(());
    }
    Err("unknown chat channel".into())
}

// --- In-Hub MMO Sparring Pit reducers -------------------------------------------

#[reducer]
pub fn hub_spar_attack(ctx: &ReducerContext, weapon: String, dir_x: f32, dir_y: f32, dir_z: f32) -> R {
    let p = me(ctx)?;
    let av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    if av.flags & avatar_flag::SPARRING == 0 {
        return Err("step into the sparring pit first".into());
    }
    ctx.db.hub_spar_event().insert(HubSparEvent {
        id: 0,
        room_id: av.room_id,
        from_relay_id: p.relay_id,
        to_relay_id: 0,
        kind: spar_event::ATTACK,
        weapon: hub::clean_ident(&weapon, 32),
        damage: 0,
        dir_x,
        dir_y,
        dir_z,
        at: ctx.timestamp,
    });
    Ok(())
}

#[reducer]
pub fn hub_spar_hit(
    ctx: &ReducerContext,
    target_relay_id: u32,
    weapon: String,
    damage: i16,
    dir_x: f32,
    dir_y: f32,
    dir_z: f32,
) -> R {
    let p = me(ctx)?;
    let attacker = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    if attacker.flags & avatar_flag::SPARRING == 0 {
        return Err("not in the sparring pit".into());
    }
    let target_player = ctx.db.player().relay_id().find(target_relay_id).ok_or("no such player")?;
    if target_player.identity == p.identity {
        return Err("cannot spar-hit yourself".into());
    }
    let mut victim = ctx.db.hub_avatar().identity().find(target_player.identity).ok_or("target not in hub")?;
    if victim.room_id != attacker.room_id || victim.flags & avatar_flag::SPARRING == 0 {
        return Err("target is not in your sparring pit".into());
    }
    let dmg = damage.clamp(1, 200);
    let killed = victim.spar_hp <= dmg;
    victim.spar_hp = if killed { DEFAULT_SPAR_HP } else { victim.spar_hp - dmg };
    ctx.db.hub_avatar().identity().update(victim);
    ctx.db.hub_spar_event().insert(HubSparEvent {
        id: 0,
        room_id: attacker.room_id,
        from_relay_id: p.relay_id,
        to_relay_id: target_relay_id,
        kind: if killed { spar_event::KILL } else { spar_event::HIT },
        weapon: hub::clean_ident(&weapon, 32),
        damage: dmg,
        dir_x,
        dir_y,
        dir_z,
        at: ctx.timestamp,
    });
    Ok(())
}

#[reducer]
pub fn hub_spar_respawn(ctx: &ReducerContext) -> R {
    let p = me(ctx)?;
    let mut av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    let room_id = av.room_id;
    av.spar_hp = DEFAULT_SPAR_HP;
    ctx.db.hub_avatar().identity().update(av);
    ctx.db.hub_spar_event().insert(HubSparEvent {
        id: 0,
        room_id,
        from_relay_id: p.relay_id,
        to_relay_id: p.relay_id,
        kind: spar_event::RESPAWN,
        weapon: String::new(),
        damage: 0,
        dir_x: 0.0,
        dir_y: 0.0,
        dir_z: 0.0,
        at: ctx.timestamp,
    });
    Ok(())
}

// --- Duel Cabinet reducers & occupied-cabinet shortcut --------------------------

fn launch_cabinet_match(ctx: &ReducerContext, st: &mut HubStation, p0: &Player, p1: &Player) {
    let id = alloc_match_id(ctx);
    let settings = json!({ "g_gametype": "duel", "arena_setFirstTo": "2" }).to_string();
    ctx.db.game_match().insert(GameMatch {
        id,
        playlist: "cabinet_duel".into(),
        host: p0.identity,
        made: ctx.timestamp,
        mode: "duel".into(),
        map: "duel_alley".into(),
        settings,
        drop_in: false,
        recorded: false, // Hub cabinet sets are casual / unrecorded
    });
    ctx.db.match_seat().insert(MatchSeat { id: 0, match_id: id, identity: p0.identity, slot: 0, team: 0 });
    ctx.db.match_seat().insert(MatchSeat { id: 0, match_id: id, identity: p1.identity, slot: 0, team: 1 });

    for p in [p0, p1] {
        let pid = if p.party == 0 { new_party(ctx, p, 2, 0, "") } else { p.party };
        cancel_ticket(ctx, pid);
        if let Some(mut pt) = ctx.db.party().id().find(pid) {
            pt.matched = id;
            ctx.db.party().id().update(pt);
        }
        hub_set_flag(ctx, p.identity, avatar_flag::QUEUED, false);
        hub_set_flag(ctx, p.identity, avatar_flag::IN_MATCH, true);
    }

    st.host_relay_id = p0.relay_id;
    st.match_id = id;
    st.state = station_state::PLAYING;
}

/// Sits at seat 0 or 1 of a Duel Cabinet in the caller's current hub room.
/// When both seats fill, atomically launches a casual (unrecorded) `setflow` match.
#[reducer]
pub fn hub_station_sit(ctx: &ReducerContext, station_id: String, seat_idx: u8) -> R {
    let p = me(ctx)?;
    let station_id = hub::clean_station_id(&station_id)?;
    if seat_idx > 1 {
        return Err("seat_idx must be 0 or 1".into());
    }
    let mut av = ctx.db.hub_avatar().identity().find(p.identity).ok_or("not in a hub room")?;
    let key = hub::station_key(av.room_id, &station_id);

    hub_release_stations(ctx, p.identity);

    let mut st = ctx.db.hub_station().key().find(key.clone()).unwrap_or(HubStation {
        key: key.clone(),
        room_id: av.room_id,
        station_id: station_id.clone(),
        seat0: None,
        seat1: None,
        seat0_relay: 0,
        seat1_relay: 0,
        seat0_name: String::new(),
        seat1_name: String::new(),
        host_relay_id: 0,
        match_id: 0,
        state: station_state::OPEN,
    });
    if st.state == station_state::PLAYING || st.state == station_state::LAUNCHING {
        return Err("cabinet match already in progress".into());
    }
    if seat_idx == 0 {
        if st.seat0.is_some() && st.seat0 != Some(p.identity) {
            return Err("seat 0 is taken".into());
        }
        st.seat0 = Some(p.identity);
        st.seat0_relay = p.relay_id;
        st.seat0_name = p.name.clone();
    } else {
        if st.seat1.is_some() && st.seat1 != Some(p.identity) {
            return Err("seat 1 is taken".into());
        }
        st.seat1 = Some(p.identity);
        st.seat1_relay = p.relay_id;
        st.seat1_name = p.name.clone();
    }

    av.station_id = station_id;
    av.seat_idx = seat_idx;
    av.flags |= avatar_flag::SEATED;
    ctx.db.hub_avatar().identity().update(av);

    if let (Some(id0), Some(id1)) = (st.seat0, st.seat1) {
        if id0 != id1 {
            if let (Some(p0), Some(p1)) = (ctx.db.player().identity().find(id0), ctx.db.player().identity().find(id1)) {
                launch_cabinet_match(ctx, &mut st, &p0, &p1);
            }
        }
    } else {
        st.state = station_state::WAITING;
    }

    if ctx.db.hub_station().key().find(key).is_some() {
        ctx.db.hub_station().key().update(st);
    } else {
        ctx.db.hub_station().insert(st);
    }
    Ok(())
}

#[reducer]
pub fn hub_station_leave(ctx: &ReducerContext) -> R {
    let p = me(ctx)?;
    hub_release_stations(ctx, p.identity);
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(p.identity) {
        av.station_id.clear();
        av.seat_idx = 0;
        av.flags &= !avatar_flag::SEATED;
        ctx.db.hub_avatar().identity().update(av);
    }
    Ok(())
}

// --- Proximity Clubs (v1 social) ------------------------------------------------

fn sync_avatar_club(ctx: &ReducerContext, who: Identity, club_id: u64, club_tag: String) {
    if let Some(mut av) = ctx.db.hub_avatar().identity().find(who) {
        av.club_id = club_id;
        av.club_tag = club_tag;
        ctx.db.hub_avatar().identity().update(av);
    }
}

#[reducer]
pub fn club_create(
    ctx: &ReducerContext,
    name: String,
    tag: String,
    region_id: String,
    locale: String,
    join_policy: u8,
    motd: String,
) -> R {
    let p = me(ctx)?;
    if ctx.db.club_member().identity().find(p.identity).is_some() {
        return Err("leave your current club first".into());
    }
    let name = hub::clean_club_name(&name)?;
    let tag = hub::clean_club_tag(&tag)?;
    if ctx.db.club().tag().find(tag.clone()).is_some() {
        return Err("that club tag is already taken".into());
    }
    let reg = ctx
        .db
        .region()
        .id()
        .find(region_id)
        .or_else(|| ctx.db.region().id().find(p.region_id.clone()))
        .or_else(|| ctx.db.region().iter().next())
        .ok_or("invalid region")?;
    let locale = hub::clean_locale(&locale);
    let motd = rules::clip(motd.trim(), MAX_CLUB_MOTD);
    let policy = if join_policy == club_policy::INVITE_ONLY { club_policy::INVITE_ONLY } else { club_policy::OPEN };

    let c = ctx.db.club().insert(Club {
        id: 0,
        game: p.game.clone(),
        tag: tag.clone(),
        name,
        region_id: reg.id,
        locale,
        join_policy: policy,
        motd,
        owner: p.identity,
        member_count: 1,
        created_at: ctx.timestamp,
    });
    let cur_room = ctx.db.hub_avatar().identity().find(p.identity).map(|a| a.room_id).unwrap_or(0);
    ctx.db.club_member().insert(ClubMember {
        identity: p.identity,
        relay_id: p.relay_id,
        club_id: c.id,
        name: p.name,
        role: club_role::OWNER,
        room_id: cur_room,
        joined_at: ctx.timestamp,
    });
    sync_avatar_club(ctx, p.identity, c.id, tag);
    Ok(())
}

#[reducer]
pub fn club_join(ctx: &ReducerContext, club_id: u64) -> R {
    let p = me(ctx)?;
    if ctx.db.club_member().identity().find(p.identity).is_some() {
        return Err("leave your current club first".into());
    }
    let mut c = ctx.db.club().id().find(club_id).ok_or("no such club")?;
    if c.game != p.game {
        return Err("that club is for another game".into());
    }
    if c.join_policy != club_policy::OPEN {
        return Err("that club is invite-only".into());
    }
    c.member_count = c.member_count.saturating_add(1);
    let tag = c.tag.clone();
    ctx.db.club().id().update(c);
    let cur_room = ctx.db.hub_avatar().identity().find(p.identity).map(|a| a.room_id).unwrap_or(0);
    ctx.db.club_member().insert(ClubMember {
        identity: p.identity,
        relay_id: p.relay_id,
        club_id,
        name: p.name,
        role: club_role::MEMBER,
        room_id: cur_room,
        joined_at: ctx.timestamp,
    });
    sync_avatar_club(ctx, p.identity, club_id, tag);
    Ok(())
}

fn club_remove_member(ctx: &ReducerContext, who: Identity) -> R {
    let m = ctx.db.club_member().identity().find(who).ok_or("not in a club")?;
    let cid = m.club_id;
    ctx.db.club_member().identity().delete(who);
    sync_avatar_club(ctx, who, 0, String::new());
    let mut rest: Vec<ClubMember> = ctx.db.club_member().club_id().filter(&cid).collect();
    if rest.is_empty() {
        ctx.db.club().id().delete(cid);
        let chan = hub::club_channel(cid);
        let msgs: Vec<u64> = ctx.db.hub_message().channel().filter(&chan).map(|x| x.id).collect();
        for id in msgs {
            ctx.db.hub_message().id().delete(id);
        }
        return Ok(());
    }
    if let Some(mut c) = ctx.db.club().id().find(cid) {
        c.member_count = rest.len() as u32;
        if c.owner == who {
            rest.sort_by_key(|x| (std::cmp::Reverse(x.role), x.joined_at));
            let mut next_owner = rest.remove(0);
            next_owner.role = club_role::OWNER;
            c.owner = next_owner.identity;
            ctx.db.club_member().identity().update(next_owner);
        }
        ctx.db.club().id().update(c);
    }
    Ok(())
}

#[reducer]
pub fn club_leave(ctx: &ReducerContext) -> R {
    let p = me(ctx)?;
    club_remove_member(ctx, p.identity)
}

#[reducer]
pub fn club_set_motd(ctx: &ReducerContext, motd: String) -> R {
    let p = me(ctx)?;
    let m = ctx.db.club_member().identity().find(p.identity).ok_or("not in a club")?;
    if m.role < club_role::OFFICER {
        return Err("officers or owner only".into());
    }
    let mut c = ctx.db.club().id().find(m.club_id).ok_or("no such club")?;
    c.motd = rules::clip(motd.trim(), MAX_CLUB_MOTD);
    ctx.db.club().id().update(c);
    Ok(())
}

#[reducer]
pub fn club_kick(ctx: &ReducerContext, target_relay_id: u32) -> R {
    let p = me(ctx)?;
    let actor = ctx.db.club_member().identity().find(p.identity).ok_or("not in a club")?;
    if actor.role < club_role::OFFICER {
        return Err("officers or owner only".into());
    }
    let target = ctx
        .db
        .club_member()
        .club_id()
        .filter(&actor.club_id)
        .find(|m| m.relay_id == target_relay_id)
        .ok_or("no such member in your club")?;
    if target.role >= actor.role {
        return Err("cannot kick a member of equal or higher rank".into());
    }
    club_remove_member(ctx, target.identity)
}

// --- Fighter Records (set_report + card) ----------------------------------------

/// Host reports a finished set. Unrecorded matches (Hub Duel Cabinets) return
/// Ok without altering Fighter Cards.
#[reducer]
pub fn set_report(
    ctx: &ReducerContext,
    match_id: u64,
    result: u8,
    _first_to: u8,
    runback: bool,
    seats_json: String,
) -> R {
    let p = me(ctx)?;
    let gm = ctx.db.game_match().id().find(match_id).ok_or("unknown match")?;
    if gm.host != p.identity {
        return Err("only the match host can report a set".into());
    }
    if !gm.recorded {
        return Ok(());
    }
    let arr: Vec<Value> = serde_json::from_str(&seats_json).map_err(|_| "bad seats_json")?;
    if arr.is_empty() || arr.len() > 16 {
        return Err("invalid seat count".into());
    }
    let day = records::day_of((ctx.timestamp.to_micros_since_unix_epoch().max(0) as u64) / 1_000_000);
    let known: Vec<MatchSeat> = ctx.db.match_seat().match_id().filter(&match_id).collect();
    for item in arr {
        let rid = item["id"].as_u64().unwrap_or(0) as u32;
        let slot = item["slot"].as_u64().unwrap_or(0) as u8;
        let outcome = item["outcome"].as_u64().unwrap_or(1) as u8;
        let behind = item["behind"].as_bool().unwrap_or(false);
        let hero = item["hero"].as_str().unwrap_or("").to_string();
        if slot != 0 {
            continue;
        }
        let Some(sp) = ctx.db.player().relay_id().find(rid) else { continue };
        if !known.iter().any(|s| s.identity == sp.identity && s.slot == 0) {
            continue;
        }
        let mut rec = ctx
            .db
            .fighter_record()
            .identity()
            .find(sp.identity)
            .and_then(|r| serde_json::from_str::<Record>(&r.json).ok())
            .unwrap_or_default();
        rec.apply(&sp.name, &SeatResult { outcome, behind, hero, runback }, result, day);
        let row = FighterRecord {
            identity: sp.identity,
            relay_id: sp.relay_id,
            name: sp.name.clone(),
            sets: rec.sets,
            wins: rec.wins,
            losses: rec.losses,
            active_days: rec.seniority(),
            json: serde_json::to_string(&rec).unwrap_or_default(),
        };
        if ctx.db.fighter_record().identity().find(sp.identity).is_some() {
            ctx.db.fighter_record().identity().update(row);
        } else {
            ctx.db.fighter_record().insert(row);
        }
        purr::queue_record(ctx, sp.identity);
    }
    Ok(())
}

// --- reading --------------------------------------------------------------------

fn member_json(p: &Player) -> Value {
    json!({ "id": p.relay_id, "name": p.name, "public": p.public, "lan": p.lan, "guests": p.guests })
}

/// Everything about the caller as JSON:
/// `{ "id", "public", "region_id", "party": {code, leader, max, flags, info, members:
/// [{id, name, public, lan, guests}]} | null, "invites": [{from, name,
/// code}], "queue": {playlist, stage, waited, searching} | null, "match":
/// {id, playlist, host, recorded, seats: [{id, slot, team, name, public, lan}], mode, map, settings} | null }`.
/// Ids are relay ids.
#[procedure]
pub fn state(ctx: &mut ProcedureContext) -> Result<String, String> {
    let sender = ctx.sender();
    let now = ctx.timestamp;
    ctx.try_with_tx(|tx| {
        let db = &tx.db;
        let me = db.player().identity().find(sender).ok_or("say hello first")?;
        let relay_of = |i: Identity| db.player().identity().find(i).map(|p| p.relay_id).unwrap_or(0);

        let mut out = json!({
            "id": me.relay_id,
            "public": me.public,
            "region_id": me.region_id,
            "party": null,
            "queue": null,
            "match": null
        });
        if let Some(pt) = db.party().id().find(me.party) {
            let members: Vec<Value> = members_of(db, pt.id)
                .iter()
                .filter_map(|m| db.player().identity().find(m.identity))
                .map(|p| member_json(&p))
                .collect();
            out["party"] = json!({
                "code": pt.code, "leader": relay_of(pt.leader), "max": pt.max,
                "flags": pt.flags, "info": pt.info, "members": members,
            });
            if let Some(t) = db.ticket().party().find(pt.id) {
                let waited = since(now, t.since).as_secs() as u32;
                let pl = playlists(db).into_iter().find(|p| p.id == t.playlist);
                let searching: usize = db
                    .ticket()
                    .iter()
                    .filter(|x| x.playlist == t.playlist)
                    .map(|x| seats(db, x.party))
                    .sum();
                out["queue"] = json!({
                    "playlist": t.playlist,
                    "stage": pl.map(|p| p.stage_index(waited)).unwrap_or(0),
                    "waited": waited, "searching": searching,
                });
            }
            if let Some(m) = db.game_match().id().find(pt.matched) {
                let seats: Vec<Value> = db
                    .match_seat()
                    .match_id()
                    .filter(&m.id)
                    .filter_map(|s| {
                        db.player().identity().find(s.identity).map(|p| {
                            let name = match s.slot {
                                0 => p.name.clone(),
                                n => p.guests.get(n as usize - 1).cloned().unwrap_or_default(),
                            };
                            json!({ "id": p.relay_id, "slot": s.slot, "team": s.team, "name": name,
                                    "public": p.public, "lan": p.lan })
                        })
                    })
                    .collect();
                let settings: Value = serde_json::from_str(&m.settings).unwrap_or(json!({}));
                out["match"] = json!({ "id": m.id, "playlist": m.playlist, "host": relay_of(m.host), "seats": seats,
                                       "mode": m.mode, "map": m.map, "settings": settings,
                                       "drop_in": m.drop_in, "recorded": m.recorded });
            }
        }
        let invites: Vec<Value> = db
            .party_invite()
            .to()
            .filter(&sender)
            .filter_map(|i| {
                let from = db.player().identity().find(i.from)?;
                let pt = db.party().id().find(i.party)?;
                Some(json!({ "from": from.relay_id, "name": from.name, "code": pt.code }))
            })
            .collect();
        out["invites"] = json!(invites);
        Ok(out.to_string())
    })
}

/// Returns the cabinet host's relay/punch endpoints for a 3rd player walking up
/// to an occupied Duel Cabinet to press Join Queue or Spectate.
#[procedure]
pub fn station_connect(ctx: &mut ProcedureContext, station_id: String) -> Result<String, String> {
    let sender = ctx.sender();
    ctx.try_with_tx(|tx| {
        let db = &tx.db;
        let av = db.hub_avatar().identity().find(sender).ok_or("not in a hub room")?;
        let key = hub::station_key(av.room_id, &station_id);
        let st = db.hub_station().key().find(key).ok_or("cabinet is empty")?;
        if st.host_relay_id == 0 || st.match_id == 0 {
            return Err("no active match at this cabinet".into());
        }
        let host = db.player().relay_id().find(st.host_relay_id).ok_or("cabinet host is offline")?;
        Ok(json!({
            "match_id": st.match_id,
            "host_relay_id": host.relay_id,
            "host_name": host.name,
            "public": host.public,
            "lan": host.lan,
        })
        .to_string())
    })
}

/// Fighter card JSON for `relay_id` (0 = caller). Same shape as `bwlive-server`.
#[procedure]
pub fn card(ctx: &mut ProcedureContext, relay_id: u32) -> Result<String, String> {
    let sender = ctx.sender();
    ctx.try_with_tx(|tx| {
        let db = &tx.db;
        let target = if relay_id == 0 {
            db.player().identity().find(sender).ok_or("say hello first")?
        } else {
            match db.player().relay_id().find(relay_id) {
                Some(p) => p,
                None => return Ok(json!({ "id": relay_id, "none": true }).to_string()),
            }
        };
        let rec = db
            .fighter_record()
            .identity()
            .find(target.identity)
            .and_then(|r| serde_json::from_str::<Record>(&r.json).ok())
            .unwrap_or_default();
        let card = rec.card_json(target.relay_id, &target.name);
        // "purr": the player proved a PurrNet account (purr.rs).
        let linked = purr::is_linked(db, target.identity);
        Ok(match serde_json::from_str::<Value>(&card) {
            Ok(mut v) if v.is_object() => {
                v["purr"] = json!(linked);
                v.to_string()
            }
            _ => card,
        })
    })
}

/// Players of the caller's game: `[{id, name, status, code}]`, where code
/// is their party's room code if it's joinable (else "").
#[procedure]
pub fn players(ctx: &mut ProcedureContext) -> Result<String, String> {
    let sender = ctx.sender();
    ctx.try_with_tx(|tx| {
        let db = &tx.db;
        let me = db.player().identity().find(sender).ok_or("say hello first")?;
        let list: Vec<Value> = db
            .player()
            .iter()
            .filter(|p| p.game == me.game && p.identity != sender)
            .take(200)
            .map(|p| {
                let code = db
                    .party()
                    .id()
                    .find(p.party)
                    .filter(|pt| pt.flags & rules::FLAG_JOINABLE != 0)
                    .map(|pt| pt.code)
                    .unwrap_or_default();
                json!({ "id": p.relay_id, "name": p.name, "status": p.status, "code": code })
            })
            .collect();
        Ok(Value::Array(list).to_string())
    })
}

/// The playlists, as JSON, for menus.
#[procedure]
pub fn list_playlists(ctx: &mut ProcedureContext) -> Result<String, String> {
    ctx.try_with_tx(|tx| {
        let v: Vec<Value> = playlists(&tx.db)
            .iter()
            .map(|p| {
                let modes: Vec<Value> = p.modes.iter().map(|m| json!({ "id": m.id, "name": m.name, "maps": m.maps })).collect();
                json!({ "id": p.id, "name": p.name, "description": p.description, "game": p.game, "players": p.players(), "teams": p.teams, "modes": modes,
                        "drop_in": p.drop_in })
            })
            .collect();
        Ok::<String, String>(Value::Array(v).to_string())
    })
}
