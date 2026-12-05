//! Online Hub & Proximity Club rules shared by the SpacetimeDB module and tests.
//! Original code, ISC licence.

use crate::party::clip;

pub const DEFAULT_ROOM_CAPACITY: u16 = 48;
pub const MAX_CHAT_LEN: usize = 160;
pub const MAX_CHAT_PER_CHANNEL: usize = 40;
pub const MAX_CLUB_NAME: usize = 32;
pub const MAX_CLUB_TAG: usize = 5;
pub const MIN_CLUB_TAG: usize = 2;
pub const MAX_CLUB_LOCALE: usize = 32;
pub const MAX_CLUB_MOTD: usize = 128;
pub const MAX_HERO_ID: usize = 32;
pub const MAX_STATION_ID: usize = 24;
pub const DEFAULT_SPAR_HP: i16 = 100;

/// Bit flags stored on `hub_avatar.flags`.
pub mod avatar_flag {
    pub const CROUCH: u16 = 1 << 0;
    pub const AIR: u16 = 1 << 1;
    pub const SPARRING: u16 = 1 << 2;
    pub const QUEUED: u16 = 1 << 3;
    pub const SEATED: u16 = 1 << 4;
    pub const IN_MATCH: u16 = 1 << 5;
}

/// States for `hub_station.state`.
pub mod station_state {
    pub const OPEN: u8 = 0;
    pub const WAITING: u8 = 1;
    pub const LAUNCHING: u8 = 2;
    pub const PLAYING: u8 = 3;
}

/// Kinds for `hub_spar_event.kind`.
pub mod spar_event {
    pub const ATTACK: u8 = 0;
    pub const HIT: u8 = 1;
    pub const KILL: u8 = 2;
    pub const RESPAWN: u8 = 3;
}

/// Kinds for `hub_message.kind`.
pub mod message_kind {
    pub const TEXT: u8 = 0;
    pub const STAMP: u8 = 1;
}

/// Roles for `club_member.role`.
pub mod club_role {
    pub const MEMBER: u8 = 0;
    pub const OFFICER: u8 = 1;
    pub const OWNER: u8 = 2;
}

/// Join policies for `club.join_policy`.
pub mod club_policy {
    pub const OPEN: u8 = 0;
    pub const INVITE_ONLY: u8 = 1;
}

/// Default regional clusters seeded on module init.
/// `master_region` matches QuakeWorld / DarkPlaces `sv_region` values.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DefaultRegion {
    pub id: &'static str,
    pub name: &'static str,
    pub master_region: u8,
}

pub const DEFAULT_REGIONS: &[DefaultRegion] = &[
    DefaultRegion { id: "na-west", name: "North America West", master_region: 1 },
    DefaultRegion { id: "na-east", name: "North America East", master_region: 0 },
    DefaultRegion { id: "eu-west", name: "Europe West", master_region: 3 },
    DefaultRegion { id: "ap-east", name: "Asia Pacific", master_region: 4 },
    DefaultRegion { id: "sa-east", name: "South America", master_region: 2 },
    DefaultRegion { id: "oc-east", name: "Oceania", master_region: 5 },
];

/// Validates and normalizes a club tag (2-5 ASCII alphanumeric chars, uppercase).
pub fn clean_club_tag(raw: &str) -> Result<String, String> {
    let tag: String = raw.trim().chars().filter(|c| c.is_ascii_alphanumeric()).map(|c| c.to_ascii_uppercase()).collect();
    if tag.len() < MIN_CLUB_TAG || tag.len() > MAX_CLUB_TAG {
        return Err(format!("club tag must be {MIN_CLUB_TAG}-{MAX_CLUB_TAG} letters or digits"));
    }
    Ok(tag)
}

/// Validates and cleans a club name (non-empty, control chars stripped, clipped).
pub fn clean_club_name(raw: &str) -> Result<String, String> {
    let s: String = raw.chars().filter(|c| !c.is_control()).collect();
    let s = clip(s.trim(), MAX_CLUB_NAME);
    if s.len() < 2 {
        return Err("club name must be at least 2 characters".into());
    }
    Ok(s)
}

/// Cleans an optional free-text locale/scene label (e.g., "SoCal", "PNW", "London").
pub fn clean_locale(raw: &str) -> String {
    let s: String = raw.chars().filter(|c| !c.is_control()).collect();
    clip(s.trim(), MAX_CLUB_LOCALE)
}

/// Cleans a chat message or quick stamp; returns None when empty.
pub fn clean_chat(raw: &str) -> Option<String> {
    let s: String = raw.chars().filter(|c| !c.is_control()).collect();
    let s = clip(s.trim(), MAX_CHAT_LEN);
    if s.is_empty() {
        None
    } else {
        Some(s)
    }
}

/// Validates a hub station identifier (e.g., "cab_01", letters/digits/_/-).
pub fn clean_station_id(raw: &str) -> Result<String, String> {
    let s = raw.trim();
    if s.is_empty() || s.len() > MAX_STATION_ID || !s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-') {
        return Err("invalid station id".into());
    }
    Ok(s.to_string())
}

/// Validates a hero id or weapon id (empty allowed when unspecified).
pub fn clean_ident(raw: &str, max: usize) -> String {
    let s = raw.trim();
    if s.is_empty() || s.len() > max || !s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || b == b'-') {
        return String::new();
    }
    s.to_string()
}

/// Builds the primary key for `hub_station`.
pub fn station_key(room_id: u64, station_id: &str) -> String {
    format!("{room_id}:{station_id}")
}

/// Builds the channel key for room chat.
pub fn room_channel(room_id: u64) -> String {
    format!("room:{room_id}")
}

/// Builds the channel key for club chat.
pub fn club_channel(club_id: u64) -> String {
    format!("club:{club_id}")
}

/// Ranks a club for proximity discovery: lower score = closer / more relevant.
/// Clubs in the player's lowest-RTT region (or with a lower relay RTT) come first,
/// breaking ties by active online members in nearby shards.
pub fn proximity_rank_key(region_rtt_ms: Option<u32>, online_members: u32, total_members: u32) -> (u32, u32, u32) {
    let rtt_bucket = match region_rtt_ms {
        Some(ms) => (ms / 25).min(400),
        None => 999,
    };
    (rtt_bucket, u32::MAX - online_members, u32::MAX - total_members)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn club_validation() {
        assert_eq!(clean_club_tag(" stl ").unwrap(), "STL");
        assert_eq!(clean_club_tag("ab-12!").unwrap(), "AB12");
        assert!(clean_club_tag("a").is_err());
        assert!(clean_club_tag("abcdef").is_err());
        assert_eq!(clean_club_name("  SoCal Strikers \n").unwrap(), "SoCal Strikers");
        assert!(clean_club_name("x").is_err());
        assert_eq!(clean_locale("  PNW / Seattle\t"), "PNW / Seattle");
    }

    #[test]
    fn chat_and_stations() {
        assert_eq!(clean_chat("  GGs!\x07  "), Some("GGs!".into()));
        assert_eq!(clean_chat("   \n\t "), None);
        assert_eq!(clean_station_id("cab_01").unwrap(), "cab_01");
        assert!(clean_station_id("bad station!").is_err());
        assert_eq!(station_key(7, "cab_02"), "7:cab_02");
        assert_eq!(room_channel(7), "room:7");
        assert_eq!(club_channel(3), "club:3");
    }

    #[test]
    fn proximity_sorting_prefers_low_rtt_then_online_members() {
        let near_active = proximity_rank_key(Some(22), 5, 10);
        let near_quiet = proximity_rank_key(Some(24), 0, 50);
        let far_huge = proximity_rank_key(Some(140), 40, 200);
        let unknown = proximity_rank_key(None, 10, 10);
        assert!(near_active < near_quiet);
        assert!(near_quiet < far_huge);
        assert!(far_huge < unknown);
    }
}
