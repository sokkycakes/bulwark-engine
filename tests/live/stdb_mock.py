#!/usr/bin/env python3
"""Minimal SpacetimeDB v1.json.spacetimedb WebSocket + HTTP test double for
Bulwark Engine's src/net/stdb.c integration tests. Implements the exact
tables, reducers, and procedures of services/live/stdb/src/lib.rs."""

import base64
import hashlib
import json
import selectors
import socket
import struct
import sys
import time
import urllib.parse

WS_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def ws_encode_frame(text: str) -> bytes:
    payload = text.encode("utf-8")
    n = len(payload)
    if n < 126:
        hdr = bytes([0x81, n])
    elif n < 65536:
        hdr = struct.pack("!BBH", 0x81, 126, n)
    else:
        hdr = struct.pack("!BBQ", 0x81, 127, n)
    return hdr + payload


class StdbState:
    def __init__(self, relay_addr: str):
        self.next_id = 1
        self.regions = {
            "na-west": {"id": "na-west", "name": "North America West", "relay_addr": relay_addr, "master_region": 1},
            "eu-west": {"id": "eu-west", "name": "Europe West", "relay_addr": relay_addr, "master_region": 3},
        }
        self.players = {}      # identity -> dict
        self.rooms = {}        # room_id -> dict
        self.avatars = {}      # identity -> dict
        self.stations = {}     # key -> dict
        self.spar_events = {}  # id -> dict
        self.messages = {}     # id -> dict
        self.clubs = {}        # club_id -> dict
        self.club_members = {} # identity -> dict
        self.parties = {}      # pid -> dict
        self.tickets = {}      # pid -> dict
        self.matches = {}      # mid -> dict
        self.records = {}      # identity -> dict
        self.tokens = {}       # token -> identity
        self.clients = []      # live ws connections

    def alloc(self) -> int:
        v = self.next_id
        self.next_id += 1
        return v

    def make_identity(self):
        n = self.alloc()
        ident = f"0x{n:064x}"
        tok = f"tok_{n:016x}"
        self.tokens[tok] = ident
        return ident, tok

    def broadcast_tx(self, tables_updates):
        if not tables_updates:
            return
        # Real v1 transactions can use positional rows even when the
        # initial subscription supplies named objects.
        def encode(table, row):
            if table == "hub_room":
                fields = ("id", "game", "region_id", "shard_index", "name", "map_name", "capacity", "player_count")
                return json.dumps([row[k] for k in fields])
            return json.dumps(row)

        msg = json.dumps({
            "TransactionUpdate": {
                "status": {
                    "Committed": {
                        "tables": [
                            {
                                "table_name": tname,
                                "updates": [{"inserts": [encode(tname, r) for r in ins], "deletes": [encode(tname, r) for r in dels]}],
                            }
                            for tname, ins, dels in tables_updates
                        ]
                    }
                }
            }
        })
        frame = ws_encode_frame(msg)
        for c in list(self.clients):
            try:
                c.outbuf.extend(frame)
            except Exception:
                pass

    def send_error(self, client, err: str):
        msg = json.dumps({"TransactionUpdate": {"status": {"Failed": err}}})
        client.outbuf.extend(ws_encode_frame(msg))

    def initial_sub(self, queries):
        tables = []
        def add(name, rows):
            tables.append({"table_name": name, "updates": [{"inserts": [json.dumps(r) for r in rows], "deletes": []}]})
        for q in queries:
            if "FROM region" in q:
                add("region", list(self.regions.values()))
            elif "FROM hub_room" in q:
                add("hub_room", list(self.rooms.values()))
            elif "FROM club_member" in q:
                add("club_member", list(self.club_members.values()))
            elif "FROM club" in q:
                add("club", list(self.clubs.values()))
            elif "FROM hub_avatar" in q:
                rid = int(q.split("=")[-1].strip()) if "=" in q else 0
                add("hub_avatar", [a for a in self.avatars.values() if not rid or a["room_id"] == rid])
            elif "FROM hub_station" in q:
                rid = int(q.split("=")[-1].strip()) if "=" in q else 0
                add("hub_station", [s for s in self.stations.values() if not rid or s["room_id"] == rid])
            elif "FROM hub_spar_event" in q:
                rid = int(q.split("=")[-1].strip()) if "=" in q else 0
                add("hub_spar_event", [e for e in self.spar_events.values() if not rid or e["room_id"] == rid])
            elif "FROM hub_message" in q:
                ch = q.split("'")[1] if "'" in q else ""
                add("hub_message", [m for m in self.messages.values() if not ch or m["channel"] == ch])
        return json.dumps({"InitialSubscription": {"database_update": {"tables": tables}}})

    def call_reducer(self, client, name: str, args_str: str):
        ident = client.identity
        args = json.loads(args_str) if args_str else []
        if name == "hello":
            game, pname, relay_id, pub, lan, guests = args
            p = self.players.get(ident, {})
            p.update({"identity": ident, "game": game, "name": pname, "relay_id": int(relay_id),
                      "public": pub, "lan": lan, "guests": guests, "rtt_ms": p.get("rtt_ms", 0),
                      "party": p.get("party", 0), "region_id": p.get("region_id", "")})
            self.players[ident] = p
            return
        if name == "set_rtt":
            if ident in self.players:
                self.players[ident]["rtt_ms"] = int(args[0])
            return
        if name == "bye":
            if ident in self.avatars:
                old = self.avatars.pop(ident)
                self.broadcast_tx([("hub_avatar", [], [old])])
            self.players.pop(ident, None)
            return
        if name == "hub_join_region":
            region_id, hero_id, ctop, cbot = args
            p = self.players.get(ident)
            if not p:
                return self.send_error(client, "say hello first")
            reg = self.regions.get(region_id) or next(iter(self.regions.values()))
            rm = next((r for r in self.rooms.values() if r["region_id"] == reg["id"] and r["game"] == p["game"] and r["player_count"] < r["capacity"]), None)
            if not rm:
                rid = self.alloc()
                rm = {"id": rid, "game": p["game"], "region_id": reg["id"], "shard_index": 1,
                      "name": f"{reg['name']} #1", "map_name": "hub_lounge", "capacity": 48, "player_count": 0}
                self.rooms[rid] = rm
            old_av = self.avatars.get(ident)
            updates = []
            if old_av and old_av["room_id"] != rm["id"]:
                old_rm = self.rooms.get(old_av["room_id"])
                if old_rm and old_rm["player_count"] > 0:
                    old_rm["player_count"] -= 1
                    updates.append(("hub_room", [old_rm], []))
                rm["player_count"] += 1
            elif not old_av:
                rm["player_count"] += 1
            cm = self.club_members.get(ident)
            cid = cm["club_id"] if cm else 0
            ctag = self.clubs[cid]["tag"] if cid and cid in self.clubs else ""
            av = {
                "identity": ident, "relay_id": p["relay_id"], "room_id": rm["id"], "name": p["name"],
                "club_id": cid, "club_tag": ctag, "hero_id": hero_id, "color_top": int(ctop), "color_bottom": int(cbot),
                "pos_x": 0.0, "pos_y": 0.0, "pos_z": 32.0, "yaw": 0.0, "pitch": 0.0,
                "vel_x": 0.0, "vel_y": 0.0, "vel_z": 0.0, "speed": 0.0, "flags": 0, "spar_hp": 100,
                "spar_weapon": "", "station_id": "", "seat_idx": 0, "emote": 0, "bubble_text": "",
            }
            self.avatars[ident] = av
            p["region_id"] = reg["id"]
            updates.extend([("hub_room", [rm], []), ("hub_avatar", [av], [])])
            if cm:
                cm["room_id"] = rm["id"]
                updates.append(("club_member", [cm], []))
            self.broadcast_tx(updates)
            return
        if name == "hub_move":
            av = self.avatars.get(ident)
            if not av:
                return self.send_error(client, "not in a hub room")
            px, py, pz, yaw, pitch, vx, vy, vz, spd, flags, wep = args
            av.update({"pos_x": px, "pos_y": py, "pos_z": pz, "yaw": yaw, "pitch": pitch,
                       "vel_x": vx, "vel_y": vy, "vel_z": vz, "speed": spd,
                       "flags": (av["flags"] & ~7) | (int(flags) & 7), "spar_weapon": wep})
            self.broadcast_tx([("hub_avatar", [av], [])])
            return
        if name == "hub_spar_hit":
            target_rid, wep, dmg, dx, dy, dz = args
            att = self.avatars.get(ident)
            vic = next((a for a in self.avatars.values() if a["relay_id"] == int(target_rid)), None)
            if not att or not vic or not (att["flags"] & 4) or not (vic["flags"] & 4):
                return self.send_error(client, "both players must be sparring")
            dmg = max(1, min(200, int(dmg)))
            killed = vic["spar_hp"] <= dmg
            vic["spar_hp"] = 100 if killed else vic["spar_hp"] - dmg
            ev = {"id": self.alloc(), "room_id": att["room_id"], "from_relay_id": att["relay_id"],
                  "to_relay_id": vic["relay_id"], "kind": 2 if killed else 1, "weapon": wep,
                  "damage": dmg, "dir_x": dx, "dir_y": dy, "dir_z": dz}
            self.spar_events[ev["id"]] = ev
            self.broadcast_tx([("hub_avatar", [vic], []), ("hub_spar_event", [ev], [])])
            return
        if name == "hub_spar_attack":
            wep, dx, dy, dz = args
            att = self.avatars.get(ident)
            if not att or not (att["flags"] & 4):
                return self.send_error(client, "must be sparring")
            ev = {"id": self.alloc(), "room_id": att["room_id"], "from_relay_id": att["relay_id"],
                  "to_relay_id": 0, "kind": 0, "weapon": wep,
                  "damage": 0, "dir_x": dx, "dir_y": dy, "dir_z": dz}
            self.spar_events[ev["id"]] = ev
            self.broadcast_tx([("hub_spar_event", [ev], [])])
            return
        if name == "hub_chat":
            channel, kind, text = args[0], int(args[1]), str(args[2])[:160]
            p = self.players.get(ident)
            if not p or not text.strip():
                return
            cm = self.club_members.get(ident)
            ctag = self.clubs[cm["club_id"]]["tag"] if cm and cm["club_id"] in self.clubs else ""
            msg = {"id": self.alloc(), "channel": channel, "sender_relay_id": p["relay_id"],
                   "sender_name": p["name"], "club_tag": ctag, "kind": kind, "text": text}
            self.messages[msg["id"]] = msg
            updates = [("hub_message", [msg], [])]
            if ident in self.avatars and channel.startswith("room:"):
                self.avatars[ident]["bubble_text"] = text
                updates.append(("hub_avatar", [self.avatars[ident]], []))
            self.broadcast_tx(updates)
            return
        if name == "hub_emote":
            eid, stamp = int(args[0]), str(args[1])[:40]
            av = self.avatars.get(ident)
            if not av:
                return
            av["emote"] = eid
            av["bubble_text"] = stamp
            self.broadcast_tx([("hub_avatar", [av], [])])
            return
        if name == "hub_leave":
            av = self.avatars.pop(ident, None)
            if av:
                rm = self.rooms.get(av["room_id"])
                updates = [("hub_avatar", [], [av])]
                if rm and rm["player_count"] > 0:
                    rm["player_count"] -= 1
                    updates.append(("hub_room", [rm], []))
                cm = self.club_members.get(ident)
                if cm:
                    cm["room_id"] = 0
                    updates.append(("club_member", [cm], []))
                self.broadcast_tx(updates)
            return
        if name == "hub_join_room":
            room_id, hero_id, ctop, cbot = int(args[0]), args[1], int(args[2]), int(args[3])
            p = self.players.get(ident)
            rm = self.rooms.get(room_id)
            if not p or not rm:
                return self.send_error(client, "no such hub room")
            old = self.avatars.pop(ident, None)
            updates = []
            if old:
                old_rm = self.rooms.get(old["room_id"])
                if old_rm and old_rm["player_count"] > 0:
                    old_rm["player_count"] -= 1
                    updates.append(("hub_room", [old_rm], []))
            rm["player_count"] += 1
            cm = self.club_members.get(ident)
            cid = cm["club_id"] if cm else 0
            ctag = self.clubs[cid]["tag"] if cid and cid in self.clubs else ""
            av = {
                "identity": ident, "relay_id": p["relay_id"], "room_id": rm["id"], "name": p["name"],
                "club_id": cid, "club_tag": ctag, "hero_id": hero_id, "color_top": ctop, "color_bottom": cbot,
                "pos_x": 0.0, "pos_y": 0.0, "pos_z": 32.0, "yaw": 0.0, "pitch": 0.0,
                "vel_x": 0.0, "vel_y": 0.0, "vel_z": 0.0, "speed": 0.0, "flags": 0, "spar_hp": 100,
                "spar_weapon": "", "station_id": "", "seat_idx": 0, "emote": 0, "bubble_text": "",
            }
            self.avatars[ident] = av
            updates.extend([("hub_room", [rm], []), ("hub_avatar", [av], [])])
            if cm:
                cm["room_id"] = rm["id"]
                updates.append(("club_member", [cm], []))
            self.broadcast_tx(updates)
            return
        if name == "hub_station_leave":
            av = self.avatars.get(ident)
            if not av or not av["station_id"]:
                return
            key = f"{av['room_id']}:{av['station_id']}"
            st = self.stations.get(key)
            av["station_id"] = ""
            av["flags"] &= ~16
            updates = [("hub_avatar", [av], [])]
            if st:
                if st.get("_id0") == ident:
                    st["_id0"] = None
                    st["seat0_relay"] = 0
                    st["seat0_name"] = ""
                if st.get("_id1") == ident:
                    st["_id1"] = None
                    st["seat1_relay"] = 0
                    st["seat1_name"] = ""
                st["state"] = 1 if (st.get("_id0") or st.get("_id1")) else 0
                pub_st = {k: v for k, v in st.items() if not k.startswith("_")}
                updates.append(("hub_station", [pub_st], []))
            self.broadcast_tx(updates)
            return
        if name == "club_create":
            cname, tag, reg_id, locale, policy, motd = args
            p = self.players.get(ident)
            if not p:
                return self.send_error(client, "say hello first")
            cid = self.alloc()
            cur_room = self.avatars[ident]["room_id"] if ident in self.avatars else 0
            c = {"id": cid, "game": p["game"], "tag": tag.upper(), "name": cname, "region_id": reg_id,
                 "locale": locale, "join_policy": int(policy), "motd": motd, "member_count": 1}
            cm = {"identity": ident, "relay_id": p["relay_id"], "club_id": cid, "name": p["name"], "role": 2, "room_id": cur_room}
            self.clubs[cid] = c
            self.club_members[ident] = cm
            updates = [("club", [c], []), ("club_member", [cm], [])]
            if ident in self.avatars:
                self.avatars[ident]["club_id"] = cid
                self.avatars[ident]["club_tag"] = c["tag"]
                updates.append(("hub_avatar", [self.avatars[ident]], []))
            self.broadcast_tx(updates)
            return
        if name == "club_join":
            cid = int(args[0])
            p = self.players.get(ident)
            c = self.clubs.get(cid)
            if not p or not c:
                return self.send_error(client, "no such club")
            c["member_count"] += 1
            cur_room = self.avatars[ident]["room_id"] if ident in self.avatars else 0
            cm = {"identity": ident, "relay_id": p["relay_id"], "club_id": cid, "name": p["name"], "role": 0, "room_id": cur_room}
            self.club_members[ident] = cm
            updates = [("club", [c], []), ("club_member", [cm], [])]
            if ident in self.avatars:
                self.avatars[ident]["club_id"] = cid
                self.avatars[ident]["club_tag"] = c["tag"]
                updates.append(("hub_avatar", [self.avatars[ident]], []))
            self.broadcast_tx(updates)
            return
        if name == "club_set_motd":
            cm = self.club_members.get(ident)
            if not cm or cm["role"] < 1:
                return self.send_error(client, "officers or owner only")
            c = self.clubs.get(cm["club_id"])
            if c:
                c["motd"] = str(args[0])[:128]
                self.broadcast_tx([("club", [c], [])])
            return
        if name == "club_leave":
            cm = self.club_members.pop(ident, None)
            if cm:
                c = self.clubs.get(cm["club_id"])
                updates = [("club_member", [], [cm])]
                if c and c["member_count"] > 0:
                    c["member_count"] -= 1
                    updates.append(("club", [c], []))
                if ident in self.avatars:
                    self.avatars[ident]["club_id"] = 0
                    self.avatars[ident]["club_tag"] = ""
                    updates.append(("hub_avatar", [self.avatars[ident]], []))
                self.broadcast_tx(updates)
            return
        if name == "hub_station_sit":
            station_id, seat_idx = args[0], int(args[1])
            p = self.players.get(ident)
            av = self.avatars.get(ident)
            if not p or not av:
                return self.send_error(client, "not in a hub room")
            updates = []
            # Release any previous seat held by this player first
            if av["station_id"]:
                old_key = f"{av['room_id']}:{av['station_id']}"
                old_st = self.stations.get(old_key)
                if old_st:
                    if old_st.get("_id0") == ident:
                        old_st["_id0"] = None
                        old_st["seat0_relay"] = 0
                        old_st["seat0_name"] = ""
                    if old_st.get("_id1") == ident:
                        old_st["_id1"] = None
                        old_st["seat1_relay"] = 0
                        old_st["seat1_name"] = ""
                    old_st["state"] = 1 if (old_st.get("_id0") or old_st.get("_id1")) else 0
                    if old_key != f"{av['room_id']}:{station_id}":
                        updates.append(("hub_station", [{k: v for k, v in old_st.items() if not k.startswith("_")}], []))
            key = f"{av['room_id']}:{station_id}"
            st = self.stations.get(key, {
                "key": key, "room_id": av["room_id"], "station_id": station_id,
                "seat0_relay": 0, "seat1_relay": 0, "seat0_name": "", "seat1_name": "",
                "host_relay_id": 0, "match_id": 0, "state": 0, "_id0": None, "_id1": None,
            })
            if seat_idx == 0:
                st["_id0"] = ident
                st["seat0_relay"] = p["relay_id"]
                st["seat0_name"] = p["name"]
            else:
                st["_id1"] = ident
                st["seat1_relay"] = p["relay_id"]
                st["seat1_name"] = p["name"]
            av["station_id"] = station_id
            av["seat_idx"] = seat_idx
            av["flags"] |= 16
            if st["_id0"] and st["_id1"] and st["_id0"] != st["_id1"]:
                p0, p1 = self.players[st["_id0"]], self.players[st["_id1"]]
                mid = self.alloc() + 1000
                self.matches[mid] = {
                    "id": mid, "playlist": "cabinet_duel", "host": p0["relay_id"], "recorded": False,
                    "mode": "duel", "map": "duel_alley", "settings": {"g_gametype": "duel", "arena_setFirstTo": "2"},
                    "seats": [
                        {"id": p0["relay_id"], "slot": 0, "team": 0, "name": p0["name"], "public": p0["public"], "lan": p0["lan"]},
                        {"id": p1["relay_id"], "slot": 0, "team": 1, "name": p1["name"], "public": p1["public"], "lan": p1["lan"]},
                    ],
                }
                for pp in (p0, p1):
                    pid = pp.get("party") or self.alloc()
                    pp["party"] = pid
                    self.parties[pid] = {"code": f"P{pid:05d}", "leader": pp["relay_id"], "max": 2, "flags": 0,
                                         "info": "", "members": [pp], "matched": mid}
                st["host_relay_id"] = p0["relay_id"]
                st["match_id"] = mid
                st["state"] = 3
            else:
                st["state"] = 1
            self.stations[key] = st
            pub_st = {k: v for k, v in st.items() if not k.startswith("_")}
            updates.extend([("hub_station", [pub_st], []), ("hub_avatar", [av], [])])
            self.broadcast_tx(updates)
            return
        if name == "queue":
            pl_id = args[0]
            p = self.players.get(ident)
            if not p:
                return self.send_error(client, "say hello first")
            pid = p.get("party") or self.alloc()
            p["party"] = pid
            self.parties[pid] = {"code": f"Q{pid:05d}", "leader": p["relay_id"], "max": 2, "flags": 0,
                                 "info": "", "members": [p], "matched": 0}
            self.tickets[pid] = {"playlist": pl_id, "since": time.time(), "ident": ident}
            av = self.avatars.get(ident)
            if av:
                av["flags"] |= 8
                self.broadcast_tx([("hub_avatar", [av], [])])
            # Pair immediately if 2 tickets in same playlist
            same = [k for k, t in self.tickets.items() if t["playlist"] == pl_id]
            if len(same) >= 2:
                k0, k1 = same[0], same[1]
                p0 = self.players[self.tickets.pop(k0)["ident"]]
                p1 = self.players[self.tickets.pop(k1)["ident"]]
                mid = self.alloc() + 2000
                self.matches[mid] = {
                    "id": mid, "playlist": pl_id, "host": p0["relay_id"], "recorded": True,
                    "mode": "duel", "map": "duel_alley", "settings": {"g_gametype": "duel", "arena_setFirstTo": "2"},
                    "seats": [
                        {"id": p0["relay_id"], "slot": 0, "team": 0, "name": p0["name"], "public": p0["public"], "lan": p0["lan"]},
                        {"id": p1["relay_id"], "slot": 0, "team": 1, "name": p1["name"], "public": p1["public"], "lan": p1["lan"]},
                    ],
                }
                self.parties[k0]["matched"] = mid
                self.parties[k1]["matched"] = mid
            return
        if name == "queue_cancel":
            p = self.players.get(ident)
            if p and p.get("party"):
                self.tickets.pop(p["party"], None)
            av = self.avatars.get(ident)
            if av and (av["flags"] & 8):
                av["flags"] &= ~8
                self.broadcast_tx([("hub_avatar", [av], [])])
            return
        if name == "set_report":
            mid = int(args[0])
            seats = json.loads(args[4])
            m = self.matches.get(mid)
            if not m or not m.get("recorded", True):
                return
            for s in seats:
                rid = int(s["id"])
                tp = next((x for x in self.players.values() if x["relay_id"] == rid), None)
                if not tp:
                    continue
                rec = self.records.setdefault(tp["identity"], {"sets": 0, "completed": 0, "wins": 0, "losses": 0, "form": ""})
                rec["sets"] += 1
                if int(s["outcome"]) == 0:
                    rec["wins"] += 1
                    rec["completed"] += 1
                    rec["form"] = (rec["form"] + "W")[-10:]
                else:
                    rec["losses"] += 1
                    rec["completed"] += 1
                    rec["form"] = (rec["form"] + "L")[-10:]
            return

    def call_proc(self, ident: str, proc: str, body: str) -> str:
        args = json.loads(body) if body.strip() else []
        if proc == "state":
            p = self.players.get(ident)
            if not p:
                return json.dumps({"Err": "say hello first"})
            out = {"id": p["relay_id"], "public": p["public"], "region_id": p["region_id"],
                   "party": None, "queue": None, "match": None, "invites": []}
            pid = p.get("party", 0)
            if pid and pid in self.parties:
                pt = self.parties[pid]
                out["party"] = {
                    "code": pt["code"], "leader": pt["leader"], "max": pt["max"], "flags": pt["flags"], "info": pt["info"],
                    "members": [{"id": m["relay_id"], "name": m["name"], "public": m["public"], "lan": m["lan"], "guests": m["guests"]} for m in pt["members"]],
                }
                if pid in self.tickets:
                    out["queue"] = {"playlist": self.tickets[pid]["playlist"], "stage": 0, "waited": 1, "searching": len(self.tickets)}
                if pt.get("matched") in self.matches:
                    out["match"] = self.matches[pt["matched"]]
            return json.dumps([0, json.dumps(out)])
        if proc == "card":
            rid = int(args[0]) if args else 0
            tp = self.players.get(ident) if rid == 0 else next((x for x in self.players.values() if x["relay_id"] == rid), None)
            if not tp:
                return json.dumps({"Ok": json.dumps({"id": rid, "none": True})})
            rec = self.records.get(tp["identity"], {"sets": 0, "completed": 0, "wins": 0, "losses": 0, "form": ""})
            card = {"id": tp["relay_id"], "name": tp["name"], "sets": rec["sets"], "completed": rec["completed"],
                    "completion": 100, "wins": rec["wins"], "losses": rec["losses"], "quits": 0, "quits_behind": 0,
                    "disconnects": 0, "runbacks": 0, "forfeit_wins": 0, "active_days": 1 if rec["completed"] else 0,
                    "form": rec["form"], "heroes": []}
            return json.dumps({"Ok": json.dumps(card, separators=(",", ":"))})
        if proc == "station_connect":
            sid = args[0] if args else ""
            av = self.avatars.get(ident)
            st = self.stations.get(f"{av['room_id']}:{sid}") if av else None
            if not st or not st["host_relay_id"]:
                return json.dumps({"Err": "no active match at this cabinet"})
            host = next((x for x in self.players.values() if x["relay_id"] == st["host_relay_id"]), None)
            if not host:
                return json.dumps({"Err": "host offline"})
            return json.dumps({"Ok": json.dumps({
                "match_id": st["match_id"], "host_relay_id": host["relay_id"], "host_name": host["name"],
                "public": host["public"], "lan": host["lan"],
            })})
        if proc == "list_playlists":
            return json.dumps({"Ok": json.dumps([{"id": "duel", "name": "Duel", "players": 2, "teams": 2, "drop_in": False, "modes": []}])})
        return json.dumps({"Err": f"unknown procedure {proc}"})


class Conn:
    def __init__(self, sock):
        self.sock = sock
        self.inbuf = bytearray()
        self.outbuf = bytearray()
        self.is_ws = False
        self.identity = ""
        self.token = ""


def parse_ws_frames(conn, state):
    buf = conn.inbuf
    while len(buf) >= 2:
        b0, b1 = buf[0], buf[1]
        op = b0 & 0x0F
        masked = bool(b1 & 0x80)
        plen = b1 & 0x7F
        pos = 2
        if plen == 126:
            if len(buf) < pos + 2:
                return
            plen = struct.unpack("!H", buf[pos:pos + 2])[0]
            pos += 2
        elif plen == 127:
            if len(buf) < pos + 8:
                return
            plen = struct.unpack("!Q", buf[pos:pos + 8])[0]
            pos += 8
        mask = b"\x00\x00\x00\x00"
        if masked:
            if len(buf) < pos + 4:
                return
            mask = bytes(buf[pos:pos + 4])
            pos += 4
        if len(buf) < pos + plen:
            return
        payload = bytearray(buf[pos:pos + plen])
        del buf[:pos + plen]
        if masked:
            for i in range(plen):
                payload[i] ^= mask[i & 3]
        if op == 8:
            raise ConnectionError("closed")
        if op == 1:
            msg = json.loads(payload.decode("utf-8"))
            if "Subscribe" in msg:
                qs = msg["Subscribe"].get("query_strings", [])
                conn.outbuf.extend(ws_encode_frame(state.initial_sub(qs)))
            elif "CallReducer" in msg:
                cr = msg["CallReducer"]
                state.call_reducer(conn, cr["reducer"], cr.get("args", "[]"))


def handle_http_or_ws(conn, state):
    sep = conn.inbuf.find(b"\r\n\r\n")
    if sep < 0:
        return False
    head = conn.inbuf[:sep].decode("latin1")
    lines = head.split("\r\n")
    method, path, _ = lines[0].split(" ", 2)
    hdrs = {}
    for line in lines[1:]:
        if ":" in line:
            k, v = line.split(":", 1)
            hdrs[k.strip().lower()] = v.strip()

    if hdrs.get("upgrade", "").lower() == "websocket":
        key = hdrs["sec-websocket-key"]
        accept = base64.b64encode(hashlib.sha1((key + WS_GUID).encode()).digest()).decode()
        auth = hdrs.get("authorization", "")
        tok = auth[7:].strip() if auth.lower().startswith("bearer ") else ""
        if tok and tok in state.tokens:
            conn.token = tok
            conn.identity = state.tokens[tok]
        else:
            conn.identity, conn.token = state.make_identity()
        resp = (
            "HTTP/1.1 101 Switching Protocols\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Accept: {accept}\r\n"
            "Sec-WebSocket-Protocol: v1.json.spacetimedb\r\n\r\n"
        ).encode()
        conn.outbuf.extend(resp)
        conn.outbuf.extend(ws_encode_frame(json.dumps({
            "IdentityToken": {"identity": conn.identity, "token": conn.token, "connection_id": "0x1"}
        })))
        del conn.inbuf[:sep + 4]
        conn.is_ws = True
        state.clients.append(conn)
        return True

    clen = int(hdrs.get("content-length", "0"))
    if len(conn.inbuf) < sep + 4 + clen:
        return False
    body = conn.inbuf[sep + 4:sep + 4 + clen].decode("utf-8", errors="replace")
    del conn.inbuf[:sep + 4 + clen]

    auth = hdrs.get("authorization", "")
    tok = auth[7:].strip() if auth.lower().startswith("bearer ") else ""
    ident = state.tokens.get(tok, "")
    parts = [p for p in urllib.parse.urlparse(path).path.split("/") if p]
    if method == "POST" and len(parts) >= 5 and parts[0] == "v1" and parts[1] == "database" and parts[3] == "call":
        res_body = state.call_proc(ident, parts[4], body).encode("utf-8")
        resp = (
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
            f"Content-Length: {len(res_body)}\r\n"
            "Connection: close\r\n\r\n"
        ).encode() + res_body
    else:
        resp = b"HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
    conn.outbuf.extend(resp)
    return True


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 3000
    relay_addr = sys.argv[2] if len(sys.argv) > 2 else "127.0.0.1:27950"
    state = StdbState(relay_addr)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(32)
    srv.setblocking(False)
    sel = selectors.DefaultSelector()
    sel.register(srv, selectors.EVENT_READ, None)
    print(f"stdb_mock listening on 127.0.0.1:{port}", flush=True)

    conns = {}
    while True:
        for fd, c in list(conns.items()):
            ev = selectors.EVENT_READ | (selectors.EVENT_WRITE if c.outbuf else 0)
            sel.modify(c.sock, ev, c)
        for key, mask in sel.select(timeout=0.05):
            if key.data is None:
                cs, _ = srv.accept()
                cs.setblocking(False)
                c = Conn(cs)
                conns[cs.fileno()] = c
                sel.register(cs, selectors.EVENT_READ, c)
            else:
                c = key.data
                try:
                    if mask & selectors.EVENT_READ:
                        data = c.sock.recv(65536)
                        if not data:
                            raise ConnectionError("eof")
                        c.inbuf.extend(data)
                        if not c.is_ws:
                            handle_http_or_ws(c, state)
                        if c.is_ws:
                            parse_ws_frames(c, state)
                    if (mask & selectors.EVENT_WRITE) and c.outbuf:
                        sent = c.sock.send(c.outbuf)
                        del c.outbuf[:sent]
                        if not c.is_ws and not c.outbuf:
                            raise ConnectionError("http done")
                except Exception:
                    sel.unregister(c.sock)
                    conns.pop(c.sock.fileno(), None)
                    if c in state.clients:
                        state.clients.remove(c)
                    c.sock.close()


if __name__ == "__main__":
    main()
