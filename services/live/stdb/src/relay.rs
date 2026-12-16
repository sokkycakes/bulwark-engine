//! Optional SpacetimeDB transport. Only the recipient can subscribe to a
//! packet. Keep one latest datagram per directed pair, never a packet log.
use super::*;
use spacetimedb::{view, ViewContext};

#[table(accessor = relay_route)]
pub struct RelayRoute {
    #[primary_key]
    pub identity: Identity,
    #[unique]
    #[auto_inc]
    pub relay_id: u32,
    pub window: Timestamp,
    pub packets: u32,
}

#[table(accessor = relay_packet)]
pub struct RelayPacket {
    #[primary_key]
    pub pair: u64,
    #[index(btree)]
    pub recipient: Identity,
    #[index(btree)]
    pub source: u32,
    pub serial: u64,
    pub payload: String,
}

#[derive(spacetimedb::SpacetimeType)]
pub struct MyRoute {
    pub relay_id: u32,
}

#[view(accessor = my_route, public)]
pub fn my_route(ctx: &ViewContext) -> Option<MyRoute> {
    ctx.db
        .relay_route()
        .identity()
        .find(ctx.sender())
        .map(|r| MyRoute { relay_id: r.relay_id })
}

#[view(accessor = my_packets, public)]
pub fn my_packets(ctx: &ViewContext) -> Vec<RelayPacket> {
    ctx.db.relay_packet().recipient().filter(ctx.sender()).collect()
}

pub(super) fn clear(ctx: &ReducerContext, who: Identity) {
    if let Some(route) = ctx.db.relay_route().identity().find(who) {
        ctx.db.relay_packet().recipient().delete(who);
        ctx.db.relay_packet().source().delete(route.relay_id);
        ctx.db.relay_route().identity().delete(who);
    }
}

pub(super) fn register(ctx: &ReducerContext) -> u32 {
    if let Some(route) = ctx.db.relay_route().identity().find(ctx.sender()) {
        return route.relay_id;
    }
    loop {
        let route = ctx.db.relay_route().insert(RelayRoute {
            identity: ctx.sender(),
            relay_id: 0,
            window: ctx.timestamp,
            packets: 0,
        });
        if ctx.db.player().relay_id().find(route.relay_id).is_none() {
            return route.relay_id;
        }
        ctx.db.relay_route().identity().delete(ctx.sender());
    }
}

#[reducer]
pub fn relay_send(ctx: &ReducerContext, destination: u32, payload: String) -> R {
    if !(6..=2944).contains(&payload.len()) || payload.len() % 2 != 0 || !payload.bytes().all(|b| b.is_ascii_hexdigit())
    {
        return Err("invalid datagram".into());
    }
    let mut route = ctx
        .db
        .relay_route()
        .identity()
        .find(ctx.sender())
        .ok_or("not registered")?;
    let from = me(ctx)?;
    let to = ctx.db.player().relay_id().find(destination).ok_or("peer offline")?;
    if from.game != to.game || from.identity == to.identity || !to.public.is_empty() {
        return Err("incompatible peer".into());
    }
    let matched = |p: &Player| ctx.db.party().id().find(p.party).map_or(0, |pt| pt.matched);
    let mid = matched(&from);
    let same_party = from.party != 0 && from.party == to.party;
    let same_match = mid != 0 && mid == matched(&to);
    let room = |p: &Player| ctx.db.hub_avatar().identity().find(p.identity).map_or(0, |a| a.room_id);
    let same_room = room(&from) != 0 && room(&from) == room(&to);
    if !(same_match || same_party || same_room) {
        return Err("unrelated peer".into());
    }
    if since(ctx.timestamp, route.window) >= Duration::from_secs(1) {
        route.window = ctx.timestamp;
        route.packets = 0;
    }
    if route.packets >= 512 {
        return Err("relay rate limit".into());
    }
    route.packets += 1;
    ctx.db.relay_route().identity().update(route);
    let pair = ((from.relay_id as u64) << 32) | destination as u64;
    let table = ctx.db.relay_packet();
    if let Some(mut packet) = table.pair().find(pair) {
        packet.payload = payload;
        packet.serial = packet.serial.wrapping_add(1);
        table.pair().update(packet);
    } else {
        table.insert(RelayPacket {
            pair,
            recipient: to.identity,
            source: from.relay_id,
            serial: 1,
            payload,
        });
    }
    Ok(())
}
