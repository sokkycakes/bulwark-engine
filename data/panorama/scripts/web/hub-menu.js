// Stiletto Online Hub — Slide-out 2D Quick Menu controller (layout/web/hub-menu.xml).
// Reads live state from fte_query("gethub"), fte_query("getflow"), and fte_query("sb_list").
var HubMenu = ( function ()
{
	var SND_NAV = "misc/menu1", SND_OK = "misc/menu2", SND_BACK = "misc/menu3";
	var TABS = [ "quickplay", "servers", "private", "clubs", "hub", "card" ];
	var CAB_IDS = [ "cab_01", "cab_02", "cab_03", "cab_04", "cab_05", "cab_06", "cab_07", "cab_08" ];
	var HERO_NAMES = {
		hero_vagrant: "Vagrant", hero_juliet: "Juliet", hero_motionblue: "Motionblue",
		hero_skipstream: "Skipstream", hero_archstiletto: "Archstiletto",
		hero_angel: "Angel", hero_beaumont: "Beaumont", hero_collier: "Collier",
		hero_clazy: "Clazy"
	};

	var params = parseQuery();
	var activeTab = params.tab || "quickplay";
	var contextArg = params.arg || "";
	var srvSource = "internet";
	var chatChan = "room";
	var hub = null;
	var flowData = null;
	var srvData = null;
	var searchStart = 0;
	var modesOpen = false;
	var askedCard = 0;
	var askedInspectCard = 0;
	var lastCabKey = "", lastSrvKey = "", lastClubKey = "", lastHubKey = "", lastChatKey = "", lastCardKey = "";
	var noticeUntil = 0;

	function q( req )
	{
		if ( typeof fte_query !== "function" )
			return null;
		try { return fte_query( req ); } catch ( e ) { return null; }
	}
	function json( raw, def )
	{
		try { var v = JSON.parse( raw || "" ); return v === null ? def : v; } catch ( e ) { return def; }
	}
	function sound( s ) { q( "localsound:" + s ); }
	function show( id, on )
	{
		var p = $( id );
		if ( p ) p.SetHasClass( "hidden", !on );
	}
	function parseQuery()
	{
		var out = {};
		var s = typeof location !== "undefined" && location.search ? String( location.search ) : "";
		s.replace( /^\?/, "" ).split( "&" ).forEach( function ( kv )
		{
			if ( !kv ) return;
			var i = kv.indexOf( "=" );
			var k = i < 0 ? kv : kv.slice( 0, i ), v = i < 0 ? "" : kv.slice( i + 1 );
			try { out[ k ] = decodeURIComponent( v.replace( /\+/g, " " ) ); } catch ( e ) { out[ k ] = v; }
		} );
		return out;
	}
	function heroName( id )
	{
		if ( HERO_NAMES[ id ] ) return HERO_NAMES[ id ];
		var n = String( id || "" ).replace( /^hero_/, "" );
		return n ? n.charAt( 0 ).toUpperCase() + n.slice( 1 ) : "Fighter";
	}
	function fmtTime( s )
	{
		s = Math.max( 0, Math.floor( s ) );
		var m = Math.floor( s / 60 ), r = s % 60;
		return m + ":" + ( r < 10 ? "0" : "" ) + r;
	}
	function flashNotice( text, secs )
	{
		$( "#Notice" ).text = text || "";
		show( "#Notice", !!text );
		noticeUntil = text ? Date.now() + ( secs || 4 ) * 1000 : 0;
	}
	function live() { return ( flowData && flowData.live ) || {}; }
	function searching() { return !!live().queue; }

	function setTab( tab, arg )
	{
		setModesOpen( false );
		activeTab = tab || "quickplay";
		if ( typeof arg === "string" )
			contextArg = arg;
		sound( SND_NAV );
		applyTabVisibility();
		if ( activeTab === "servers" )
			refreshServers();
		if ( activeTab === "inspect" && contextArg )
		{
			var rid = parseInt( contextArg, 10 ) || 0;
			if ( rid && rid !== askedInspectCard )
			{
				askedInspectCard = rid;
				q( "flow:card:" + rid );
			}
		}
		renderAll( true );
	}

	function applyTabVisibility()
	{
		for ( var i = 0; i < TABS.length; i++ )
			$( "#Tab" + i ).SetHasClass( "is-active", TABS[ i ] === activeTab );
		show( "#PaneQuickplay", activeTab === "quickplay" );
		show( "#PaneServers", activeTab === "servers" );
		show( "#PanePrivate", activeTab === "private" );
		show( "#PaneClubs", activeTab === "clubs" );
		show( "#PaneHub", activeTab === "hub" );
		show( "#PaneCard", activeTab === "card" );
		show( "#PaneCabinet", activeTab === "cabinet" );
		show( "#PaneInspect", activeTab === "inspect" );
	}

	function close()
	{
		sound( SND_BACK );
		q( "hub:close" );
	}

	function toggleQueue()
	{
		setModesOpen( false );
		if ( searching() )
		{
			q( "flow:cancel" );
			sound( SND_BACK );
			return;
		}
		queueMode( "duel" );
	}

	function queueMode( id )
	{
		setModesOpen( false );
		if ( searching() )
		{
			flashNotice( "Cancel your current search before choosing another mode.", 3 );
			return;
		}
		var r = json( q( "flow:queue:" + id ), { ok: false } );
		sound( r.ok ? SND_OK : SND_BACK );
		if ( !r.ok )
			flashNotice( "Online matchmaking is not connected in this build.", 4 );
	}

	function cancelQueue()
	{
		q( "flow:cancel" );
		sound( SND_BACK );
	}

	function playlists()
	{
		var all = live().playlists || [];
		if ( !all.length )
			return [ { id: "2v2", name: "2v2", players: 4 } ];
		return all.filter( function ( p )
		{
			return ( !p.game || p.game === "stiletto" ) && /^[A-Za-z0-9_-]{1,31}$/.test( p.id );
		} );
	}

	function modeName( id )
	{
		if ( id === "duel" ) return "CASUAL DUEL";
		var modes = playlists();
		for ( var i = 0; i < modes.length; i++ )
			if ( modes[i].id === id ) return String( modes[i].name || id ).toUpperCase();
		return String( id ).toUpperCase();
	}

	function setModesOpen( open )
	{
		modesOpen = open;
		show( "#ModeFlyout", open );
		$( "#BtnModes" ).SetHasClass( "is-on", open );
		if ( !open ) return;
		var list = $( "#ModeList" );
		list.RemoveAndDeleteChildren();
		var others = playlists().filter( function ( p ) { return p.id !== "duel"; } );
		if ( !others.length )
			$.CreatePanel( "Label", list, "", { class: "empty-note", text: "No other queues available." } );
		others.forEach( function ( p )
		{
			var row = $.CreatePanel( "Button", list, "", { class: "cta" } );
			$.CreatePanel( "Label", row, "", { class: "cta-title", text: modeName( p.id ), hittest: "false" } );
			var desc = p.description || ( p.id === "2v2" ? "Two teams of two" : "" );
			if ( desc )
				$.CreatePanel( "Label", row, "", { class: "cta-desc", text: desc, hittest: "false" } );
			row.SetPanelEvent( "onactivate", function () { queueMode( p.id ); } );
		} );
	}

	function toggleModes()
	{
		sound( SND_NAV );
		setModesOpen( !modesOpen );
	}

	function warp( zone )
	{
		sound( SND_OK );
		q( "hub:warp:" + zone );
	}

	function sit( cabId, seat )
	{
		sound( SND_OK );
		q( "hub:sit:" + cabId + ":" + seat );
	}

	function stand()
	{
		sound( SND_BACK );
		q( "hub:stand" );
	}

	function cabinetJoin( cabId, mode )
	{
		sound( SND_OK );
		q( "hub:" + ( mode === "spectate" ? "spectate:" : "join_queue:" ) + cabId );
	}

	function setServerSource( src )
	{
		srvSource = src === "lan" ? "lan" : "internet";
		$( "#SrvSrcNet" ).SetHasClass( "is-on", srvSource === "internet" );
		$( "#SrvSrcLan" ).SetHasClass( "is-on", srvSource === "lan" );
		sound( SND_NAV );
		refreshServers();
	}

	function refreshServers()
	{
		q( "sb_refresh:" + srvSource );
		srvData = json( q( "sb_list" ), srvData );
		lastSrvKey = "";
		renderServers();
	}

	function joinServer( addr )
	{
		if ( !addr ) return;
		sound( SND_OK );
		q( "hub:server_join:" + addr );
	}

	function createPrivate( online )
	{
		sound( SND_OK );
		q( online ? "hub:private_create" : "hub:private_lan" );
	}

	function joinPrivate()
	{
		var t = String( $( "#PrivateTarget" ).text || "" ).replace( /\s+/g, "" );
		if ( !t )
		{
			flashNotice( "Enter a 6-character room code or host:port address.", 3 );
			return;
		}
		sound( SND_OK );
		q( "hub:private_join:" + t );
	}

	function createClub()
	{
		var tag = String( $( "#ClubTag" ).text || "" ).replace( /[^A-Za-z0-9]/g, "" ).toUpperCase().slice( 0, 5 );
		var name = String( $( "#ClubName" ).text || "" ).trim();
		var loc = String( $( "#ClubLocale" ).text || "" ).trim();
		if ( tag.length < 2 || name.length < 2 )
		{
			flashNotice( "Enter a 2-5 letter tag and a Club name.", 3 );
			sound( SND_BACK );
			return;
		}
		var reg = ( hub && hub.region_id && hub.region_id !== "local" ) ? hub.region_id : "na-west";
		sound( SND_OK );
		q( "hub:club_create:" + tag + "|" + reg + "|" + loc + "|" + name );
		$( "#ClubTag" ).text = "";
		$( "#ClubName" ).text = "";
		$( "#ClubLocale" ).text = "";
	}

	function joinClub( id )
	{
		sound( SND_OK );
		q( "hub:club_join:" + id );
	}

	function leaveClub()
	{
		sound( SND_BACK );
		q( "hub:club_leave" );
	}

	function setRegion( id )
	{
		sound( SND_OK );
		q( "hub:region:" + id );
	}

	function setRoom( id )
	{
		sound( SND_OK );
		q( "hub:room:" + id );
	}

	function emote( id, text )
	{
		sound( SND_OK );
		q( "hub:emote:" + id + ":" + text );
	}

	function setChatChan( ch )
	{
		chatChan = ch === "club" ? "club" : "room";
		$( "#ChatChRoom" ).SetHasClass( "is-on", chatChan === "room" );
		$( "#ChatChClub" ).SetHasClass( "is-on", chatChan === "club" );
		sound( SND_NAV );
		lastChatKey = "";
		renderChat();
	}

	function sendChat()
	{
		var text = String( $( "#ChatInput" ).text || "" ).trim();
		if ( !text ) return;
		if ( chatChan === "club" && ( !hub || !hub.my_club_id ) )
		{
			flashNotice( "Join or create a Club first to use Club chat.", 3 );
			return;
		}
		q( "hub:chat:" + chatChan + ":" + text );
		$( "#ChatInput" ).text = "";
		sound( SND_OK );
	}

	function leaveHub()
	{
		sound( SND_BACK );
		q( "hub:leave" );
	}

	// --- Renderers ----------------------------------------------------------

	function findStation( id )
	{
		var sts = ( hub && hub.stations ) || [];
		for ( var i = 0; i < sts.length; i++ )
			if ( sts[ i ].id === id ) return sts[ i ];
		return null;
	}

	function renderHeader()
	{
		var online = !!( hub && hub.connected );
		show( "#HeaderMeta", online || ( hub && hub.sparring ) );
		show( "#StatusDot", online );
		show( "#RoomPill", online );
		$( "#StatusDot" ).SetHasClass( "is-online", online );
		var rname = ( hub && hub.room_name ) || "Online Hub";
		var rtt = ( hub && hub.rtt > 0 ) ? ( " · " + hub.rtt + "ms" ) : "";
		var pop = ( hub && hub.avatars && hub.avatars.length ) ? ( " · " + hub.avatars.length + " in shard" ) : "";
		$( "#RoomPill" ).text = rname + rtt + pop;
		show( "#SparPill", !!( hub && hub.sparring ) );

		// Search state + CTA
		var isQ = searching();
		if ( isQ && !searchStart ) searchStart = Date.now();
		if ( !isQ ) searchStart = 0;
		$( "#BtnCasualDuel" ).SetHasClass( "is-searching", isQ );
		var mode = isQ ? modeName( live().queue.playlist || "duel" ) : "";
		$( "#CasualTitle" ).text = isQ ? "SEARCHING " + mode + " (CLICK TO CANCEL)" : "CASUAL DUEL (1v1)";

		show( "#SearchRibbon", isQ );
		if ( isQ )
			$( "#RibbonText" ).text = "SEARCHING " + mode + " · " + fmtTime( ( Date.now() - searchStart ) / 1000 );

		var found = !!( flowData && flowData.match_age < 10 && !flowData.setgame && live().match );
		show( "#Found", found );

		if ( noticeUntil && Date.now() > noticeUntil )
		{
			noticeUntil = 0;
			show( "#Notice", false );
		}
	}

	function renderCabinets()
	{
		var sts = ( hub && hub.stations ) || [];
		var myName = q( "cvar:name" ) || "";
		var myCab = ( hub && hub.seated_station ) || "";
		var seated = !!myCab;
		var key = JSON.stringify( sts ) + "|" + myName + "|" + myCab;
		if ( key === lastCabKey ) return;
		lastCabKey = key;

		var list = $( "#CabinetList" );
		list.RemoveAndDeleteChildren();
		for ( var i = 0; i < CAB_IDS.length; i++ )
		{
			var cid = CAB_IDS[ i ];
			var st = findStation( cid );
			var state = st ? ( st.state || 0 ) : 0;
			var s0 = st ? ( st.seat0 || "" ) : "";
			var s1 = st ? ( st.seat1 || "" ) : "";
			var isMine = ( myCab === cid ) || ( myName && ( s0 === myName || s1 === myName ) );
			if ( isMine ) seated = true;

			var cls = "list-row " + ( state >= 2 ? "st-busy" : ( ( state === 1 || isMine ) ? "st-wait" : "st-open" ) );
			var sub = state >= 2 ? ( "IN MATCH: " + s0 + " vs " + s1 )
				: ( isMine ? "SEATED HERE — WAITING FOR OPPONENT"
				: ( state === 1 ? ( "1/2 WAITING (" + ( s0 || s1 ) + ")" ) : "OPEN — 2 SEATS FREE" ) );

			var row = $.CreatePanel( "Panel", list, "", { class: cls } );
			var info = $.CreatePanel( "Panel", row, "", { class: "row-info" } );
			$.CreatePanel( "Label", info, "", { class: "row-title", text: "DUEL CABINET #" + ( i + 1 ) } );
			$.CreatePanel( "Label", info, "", { class: "row-sub", text: sub } );
			var btns = $.CreatePanel( "Panel", row, "", { class: "row-btns" } );

			( function ( id, stState, seat0, mine )
			{
				if ( stState >= 2 )
				{
					var bq = $.CreatePanel( "Button", btns, "", { class: "btn btn-sm btn-accent" } );
					$.CreatePanel( "Label", bq, "", { text: "JOIN QUEUE", hittest: "false" } );
					bq.SetPanelEvent( "onactivate", function () { cabinetJoin( id, "queue" ); } );
					var bs = $.CreatePanel( "Button", btns, "", { class: "btn btn-sm" } );
					$.CreatePanel( "Label", bs, "", { text: "SPECTATE", hittest: "false" } );
					bs.SetPanelEvent( "onactivate", function () { cabinetJoin( id, "spectate" ); } );
				}
				else if ( mine )
				{
					var bu = $.CreatePanel( "Button", btns, "", { class: "btn btn-sm btn-danger" } );
					$.CreatePanel( "Label", bu, "", { text: "STAND UP", hittest: "false" } );
					bu.SetPanelEvent( "onactivate", function () { stand(); } );
				}
				else
				{
					var nextSeat = ( stState === 1 && seat0 ) ? 1 : 0;
					var b = $.CreatePanel( "Button", btns, "", { class: "btn btn-sm btn-accent" } );
					$.CreatePanel( "Label", b, "", { text: stState === 1 ? "CHALLENGE" : "SIT", hittest: "false" } );
					b.SetPanelEvent( "onactivate", function () { sit( id, nextSeat ); } );
				}
			} )( cid, state, s0, isMine );
		}
		show( "#BtnStand", seated );
	}

	function renderCabinetContext()
	{
		var cid = contextArg || "cab_01";
		var st = findStation( cid );
		var state = st ? ( st.state || 0 ) : 0;
		var s0 = st ? ( st.seat0 || "" ) : "";
		var s1 = st ? ( st.seat1 || "" ) : "";
		var myName = q( "cvar:name" ) || "";
		var myCab = ( hub && hub.seated_station ) || "";
		var isMine = ( myCab === cid ) || ( myName && ( s0 === myName || s1 === myName ) );
		$( "#CabTitle" ).text = "DUEL CABINET " + cid.toUpperCase();
		$( "#CabStatus" ).text = state >= 2 ? ( "IN MATCH: " + s0 + " vs " + s1 )
			: ( isMine ? "YOU ARE SEATED HERE — WAITING FOR OPPONENT"
			: ( state === 1 ? ( "WAITING FOR OPPONENT: " + ( s0 || s1 ) ) : "OPEN CABINET" ) );
		var box = $( "#CabActions" );
		box.RemoveAndDeleteChildren();
		if ( state >= 2 )
		{
			var bq = $.CreatePanel( "Button", box, "", { class: "cta" } );
			$.CreatePanel( "Label", bq, "", { class: "cta-title", text: "JOIN MATCH QUEUE", hittest: "false" } );
			$.CreatePanel( "Label", bq, "", { class: "cta-desc", text: "Connect to this cabinet host and enter the winner-stays duel queue", hittest: "false" } );
			bq.SetPanelEvent( "onactivate", function () { cabinetJoin( cid, "queue" ); } );

			var bs = $.CreatePanel( "Button", box, "", { class: "cta" } );
			$.CreatePanel( "Label", bs, "", { class: "cta-title", text: "SPECTATE MATCH", hittest: "false" } );
			$.CreatePanel( "Label", bs, "", { class: "cta-desc", text: "Watch the live match without entering the queue", hittest: "false" } );
			bs.SetPanelEvent( "onactivate", function () { cabinetJoin( cid, "spectate" ); } );
		}
		else if ( isMine )
		{
			var bu = $.CreatePanel( "Button", box, "", { class: "cta" } );
			$.CreatePanel( "Label", bu, "", { class: "cta-title", text: "STAND UP FROM CABINET", hittest: "false" } );
			$.CreatePanel( "Label", bu, "", { class: "cta-desc", text: "Leave your seat and return to walking around the lounge", hittest: "false" } );
			bu.SetPanelEvent( "onactivate", function () { stand(); close(); } );
		}
		else
		{
			var seat = ( state === 1 && s0 ) ? 1 : 0;
			var b = $.CreatePanel( "Button", box, "", { class: "cta" } );
			$.CreatePanel( "Label", b, "", { class: "cta-title", text: state === 1 ? "TAKE SEAT 2 & PLAY" : "SIT AT CABINET", hittest: "false" } );
			$.CreatePanel( "Label", b, "", { class: "cta-desc", text: "Casual unrecorded FT2 duel with infinite rematch", hittest: "false" } );
			b.SetPanelEvent( "onactivate", function () { sit( cid, seat ); } );
		}
	}

	var srvMaxPing = 0; // 0 = all, 60 = nearby (<60ms), 120 = regional (<120ms)

	function cyclePingFilter()
	{
		srvMaxPing = srvMaxPing === 0 ? 60 : ( srvMaxPing === 60 ? 120 : 0 );
		$( "#SrvPingLabel" ).text = srvMaxPing === 0 ? "ALL PINGS" : ( "< " + srvMaxPing + "MS" );
		sound( SND_NAV );
		lastSrvKey = "";
		renderServers();
	}

	function renderServers()
	{
		var rows = ( srvData && Array.isArray( srvData.servers ) ) ? srvData.servers.slice() : [];
		rows = rows.filter( function ( s )
		{
			if ( !s || !s.addr ) return false;
			var mp = String( s.map || "" ).toLowerCase();
			var gt = String( s.gametype || s.mode || "" ).toLowerCase();
			if ( mp === "hub_lounge" || gt === "hub" || mp.indexOf( "background" ) === 0 || gt === "singleplayer" ) return false;
			if ( srvSource === "lan" && !s.lan ) return false;
			if ( srvSource === "internet" && !s.internet && !s.lan ) return false;
			if ( srvMaxPing > 0 && ( typeof s.ping !== "number" || s.ping < 0 || s.ping > srvMaxPing ) ) return false;
			return true;
		} );
		rows.sort( function ( a, b )
		{
			var pa = ( a.ping >= 0 ) ? a.ping : 9999;
			var pb = ( b.ping >= 0 ) ? b.ping : 9999;
			return pa - pb;
		} );
		var kioskMap = {};
		var kiosks = ( hub && hub.kiosks ) || [];
		for ( var k = 0; k < kiosks.length; k++ )
			kioskMap[ kiosks[ k ].addr ] = kiosks[ k ].slot + 1;

		var key = srvSource + "|" + srvMaxPing + "|" + JSON.stringify( rows.slice( 0, 24 ) ) + "|" + JSON.stringify( kiosks );
		if ( key === lastSrvKey ) return;
		lastSrvKey = key;

		$( "#SrvSummary" ).text = rows.length + " server" + ( rows.length === 1 ? "" : "s" );
		var list = $( "#ServerList" );
		list.RemoveAndDeleteChildren();
		if ( !rows.length )
		{
			$.CreatePanel( "Label", list, "", { class: "empty-note", text: "No matching nearby servers — press Refresh or relax ping filter." } );
			return;
		}
		for ( var i = 0; i < Math.min( rows.length, 24 ); i++ )
		{
			var s = rows[ i ];
			var ping = ( typeof s.ping === "number" && s.ping >= 0 ) ? s.ping : -1;
			var pcls = "ping-pill" + ( ping < 0 || ping >= 110 ? " ping-bad" : ( ping >= 55 ? " ping-mid" : "" ) );
			var kslot = kioskMap[ s.addr ];
			var row = $.CreatePanel( "Panel", list, "", { class: "list-row srv-row" } );
			var info = $.CreatePanel( "Panel", row, "", { class: "row-info" } );
			$.CreatePanel( "Label", info, "", { class: "row-title",
				text: ( kslot ? "[KIOSK #" + kslot + "] " : "" ) + String( s.name || s.addr ) } );
			$.CreatePanel( "Label", info, "", { class: "row-sub",
				text: String( s.map || "?" ) + " · " + String( s.gametype || s.mode || "duel" ) + " · " + ( s.players || 0 ) + "/" + ( s.max || 0 ) } );
			var btns = $.CreatePanel( "Panel", row, "", { class: "row-btns" } );
			$.CreatePanel( "Label", btns, "", { class: pcls, text: ping >= 0 ? ( ping + "ms" ) : "--" } );
			( function ( addr )
			{
				var b = $.CreatePanel( "Button", btns, "", { class: "btn btn-sm btn-accent" } );
				$.CreatePanel( "Label", b, "", { text: "JOIN", hittest: "false" } );
				b.SetPanelEvent( "onactivate", function () { joinServer( addr ); } );
			} )( String( s.addr || "" ) );
		}
	}

	function renderClubs()
	{
		var clubs = ( hub && hub.clubs ) || [];
		var members = ( hub && hub.club_members ) || [];
		var myCid = ( hub && hub.my_club_id ) || 0;
		var key = myCid + "|" + JSON.stringify( clubs ) + "|" + JSON.stringify( members );
		if ( key === lastClubKey ) return;
		lastClubKey = key;

		var myClub = null;
		for ( var i = 0; i < clubs.length; i++ )
			if ( clubs[ i ].id === myCid ) myClub = clubs[ i ];

		show( "#MyClubBox", !!myClub );
		show( "#CreateClubBox", !myClub );
		if ( myClub )
		{
			$( "#MyClubTitle" ).text = "[" + myClub.tag + "] " + myClub.name;
			var motdPart = myClub.motd ? ( " — " + myClub.motd ) : "";
			$( "#MyClubMeta" ).text = ( myClub.region_id || "" ) + ( myClub.locale ? " · " + myClub.locale : "" ) +
				" · " + ( myClub.members || 1 ) + " members" + motdPart;
			var rbox = $( "#ClubRoster" );
			rbox.RemoveAndDeleteChildren();
			for ( var m = 0; m < members.length; m++ )
			{
				var cm = members[ m ];
				if ( cm.club_id !== myCid ) continue;
				var row = $.CreatePanel( "Panel", rbox, "", { class: "list-row" } );
				var info = $.CreatePanel( "Panel", row, "", { class: "row-info" } );
				$.CreatePanel( "Label", info, "", { class: "row-title", text: cm.name || "Member" } );
				var where = cm.room_id ? ( "Online in " + ( cm.room_name || ( "Shard #" + cm.room_id ) ) ) : "Offline";
				$.CreatePanel( "Label", info, "", { class: "row-sub", text: where } );
				if ( cm.room_id && hub && cm.room_id !== hub.room_id )
				{
					( function ( rid )
					{
						var b = $.CreatePanel( "Button", row, "", { class: "btn btn-sm btn-accent" } );
						$.CreatePanel( "Label", b, "", { text: "WARP TO SHARD", hittest: "false" } );
						b.SetPanelEvent( "onactivate", function () { setRoom( rid ); } );
					} )( cm.room_id );
				}
			}
		}

		var list = $( "#ClubList" );
		list.RemoveAndDeleteChildren();
		if ( !clubs.length )
		{
			$.CreatePanel( "Label", list, "", { class: "empty-note", text: "No nearby Clubs yet — create the first local Club above!" } );
			return;
		}
		for ( var c = 0; c < clubs.length; c++ )
		{
			var cl = clubs[ c ];
			var crow = $.CreatePanel( "Panel", list, "", { class: "list-row club-row" } );
			var cinfo = $.CreatePanel( "Panel", crow, "", { class: "row-info" } );
			var proxTag = cl.same_region ? " · NEARBY" : "";
			var rttTxt = ( typeof cl.rtt === "number" && cl.rtt >= 0 ) ? ( " · " + cl.rtt + "ms" ) : "";
			var onlTxt = cl.online_members ? ( " · " + cl.online_members + " online" ) : "";
			$.CreatePanel( "Label", cinfo, "", { class: "row-title", text: "[" + cl.tag + "] " + cl.name } );
			$.CreatePanel( "Label", cinfo, "", { class: "row-sub",
				text: ( cl.region_id || "" ) + ( cl.locale ? " · " + cl.locale : "" ) + proxTag + rttTxt + onlTxt + " · " + ( cl.members || 0 ) + " members" } );
			if ( !myCid )
			{
				( function ( cid )
				{
					var b = $.CreatePanel( "Button", crow, "", { class: "btn btn-sm btn-accent" } );
					$.CreatePanel( "Label", b, "", { text: "JOIN", hittest: "false" } );
					b.SetPanelEvent( "onactivate", function () { joinClub( cid ); } );
				} )( cl.id );
			}
		}
	}

	function renderHubRegions()
	{
		var regs = ( hub && hub.regions ) || [];
		var rms = ( hub && hub.rooms ) || [];
		var curReg = ( hub && hub.region_id ) || "";
		var curRoom = ( hub && hub.room_id ) || 0;
		var key = curReg + "|" + curRoom + "|" + JSON.stringify( regs ) + "|" + JSON.stringify( rms );
		if ( key === lastHubKey ) return;
		lastHubKey = key;

		var rrow = $( "#RegionRow" );
		rrow.RemoveAndDeleteChildren();
		for ( var i = 0; i < regs.length; i++ )
		{
			( function ( r )
			{
				var cls = "chip" + ( r.id === curReg ? " is-on" : "" );
				var b = $.CreatePanel( "Button", rrow, "", { class: cls } );
				var lbl = r.name + ( r.rtt >= 0 ? ( " (" + r.rtt + "ms)" ) : "" );
				$.CreatePanel( "Label", b, "", { text: lbl, hittest: "false" } );
				b.SetPanelEvent( "onactivate", function () { setRegion( r.id ); } );
			} )( regs[ i ] );
		}

		var slist = $( "#ShardList" );
		slist.RemoveAndDeleteChildren();
		for ( var j = 0; j < rms.length; j++ )
		{
			( function ( rm )
			{
				var row = $.CreatePanel( "Panel", slist, "", { class: "list-row" } );
				var info = $.CreatePanel( "Panel", row, "", { class: "row-info" } );
				$.CreatePanel( "Label", info, "", { class: "row-title", text: rm.name } );
				$.CreatePanel( "Label", info, "", { class: "row-sub", text: ( rm.players || 0 ) + " / " + ( rm.capacity || 48 ) + " players" } );
				var b = $.CreatePanel( "Button", row, "", { class: "btn btn-sm" + ( rm.id === curRoom ? " is-on" : "" ) } );
				$.CreatePanel( "Label", b, "", { text: rm.id === curRoom ? "HERE" : "WARP", hittest: "false" } );
				if ( rm.id !== curRoom )
					b.SetPanelEvent( "onactivate", function () { setRoom( rm.id ); } );
			} )( rms[ j ] );
		}
	}

	function renderChat()
	{
		var msgs = ( hub && hub.messages ) || [];
		var prefix = chatChan === "club" ? "club:" : "room:";
		var filtered = msgs.filter( function ( m ) { return String( m.channel || "" ).indexOf( prefix ) === 0; } );
		var key = chatChan + "|" + JSON.stringify( filtered.slice( -14 ) );
		if ( key === lastChatKey ) return;
		lastChatKey = key;

		var log = $( "#ChatLog" );
		log.RemoveAndDeleteChildren();
		if ( !filtered.length )
		{
			$.CreatePanel( "Label", log, "", { class: "empty-note", text: "No messages yet." } );
			return;
		}
		filtered.slice( -14 ).forEach( function ( m )
		{
			var who = ( m.tag ? "[" + m.tag + "] " : "" ) + ( m.sender || "Player" );
			$.CreatePanel( "Label", log, "", { class: "chat-line", text: who + ": " + ( m.text || "" ) } );
		} );
	}

	function renderCard()
	{
		var l = live();
		if ( l.connected && l.id && askedCard !== l.id )
		{
			askedCard = l.id;
			q( "flow:card:" + l.id );
		}
		var c = ( l.cards && l.id ) ? l.cards[ String( l.id ) ] : null;
		var key = JSON.stringify( c ) + "|" + ( l.connected ? 1 : 0 );
		if ( key === lastCardKey ) return;
		lastCardKey = key;

		if ( !c || c.none )
		{
			$( "#CardName" ).text = q( "cvar:name" ) || "Fighter";
			$( "#CardDays" ).text = "0";
			$( "#CardSets" ).text = "0";
			$( "#CardWL" ).text = "0 - 0";
			$( "#CardDone" ).text = "-";
			$( "#CardForm" ).RemoveAndDeleteChildren();
			$( "#CardHeroes" ).text = "Play Quick Play sets to build your Fighter Card.";
			$( "#CardMeta" ).text = "";
			return;
		}
		$( "#CardName" ).text = c.name || "Fighter";
		$( "#CardDays" ).text = String( c.active_days || 0 );
		$( "#CardSets" ).text = String( c.sets || 0 );
		$( "#CardWL" ).text = ( c.wins || 0 ) + " - " + ( c.losses || 0 );
		$( "#CardDone" ).text = ( c.sets ? c.completion : 100 ) + "%";
		var frow = $( "#CardForm" );
		frow.RemoveAndDeleteChildren();
		String( c.form || "" ).split( "" ).forEach( function ( ch )
		{
			var cell = $.CreatePanel( "Panel", frow, "", { class: "form-cell " + ch } );
			$.CreatePanel( "Label", cell, "", { text: ch, hittest: "false" } );
		} );
		$( "#CardHeroes" ).text = ( c.heroes || [] ).map( function ( h ) { return heroName( h.id ) + " (" + h.sets + ")"; } ).join( " · " ) || "-";
		var bits = [];
		if ( c.runbacks ) bits.push( c.runbacks + " runbacks" );
		if ( c.quits ) bits.push( c.quits + " quits" );
		$( "#CardMeta" ).text = bits.join( " · " );
	}

	function renderInspect()
	{
		var rid = parseInt( contextArg, 10 ) || 0;
		var avs = ( hub && hub.avatars ) || [];
		var av = null;
		for ( var i = 0; i < avs.length; i++ )
			if ( avs[ i ].relay_id === rid ) av = avs[ i ];

		var title = av ? ( ( av.tag ? "[" + av.tag + "] " : "" ) + av.name ) : ( "Fighter #" + rid );
		$( "#InspName" ).text = title;
		$( "#InspMeta" ).text = av ? ( "Hero: " + heroName( av.hero ) + ( ( av.flags & 4 ) ? " · In Sparring Pit" : " · In Lounge" ) ) : "";

		var l = live();
		var c = ( l.cards && rid ) ? l.cards[ String( rid ) ] : null;
		$( "#InspSets" ).text = c && !c.none ? String( c.sets || 0 ) : "0";
		$( "#InspWL" ).text = c && !c.none ? ( ( c.wins || 0 ) + " - " + ( c.losses || 0 ) ) : "0 - 0";
		$( "#InspHeroes" ).text = c && c.heroes && c.heroes.length
			? "Most Played: " + c.heroes.map( function ( h ) { return heroName( h.id ) + " (" + h.sets + ")"; } ).join( " · " )
			: "No recorded Quick Play sets yet.";
	}

	function renderAll( force )
	{
		if ( force )
		{
			lastCabKey = lastSrvKey = lastClubKey = lastHubKey = lastChatKey = lastCardKey = "";
		}
		renderHeader();
		if ( activeTab === "quickplay" ) renderCabinets();
		else if ( activeTab === "cabinet" ) renderCabinetContext();
		else if ( activeTab === "servers" ) renderServers();
		else if ( activeTab === "clubs" ) renderClubs();
		else if ( activeTab === "hub" ) { renderHubRegions(); renderChat(); }
		else if ( activeTab === "card" ) renderCard();
		else if ( activeTab === "inspect" ) renderInspect();
	}

	function poll()
	{
		hub = json( q( "gethub" ), hub );
		flowData = json( q( "getflow" ), flowData );
		if ( activeTab === "servers" )
			srvData = json( q( "sb_list" ), srvData );
		renderAll( false );
		$.Schedule( 0.25, poll );
	}

	Bulwark.On( "key", function ( e )
	{
		if ( !e || !e.down ) return;
		if ( e.key === "Tab" )
			close();
	} );

	applyTabVisibility();
	if ( activeTab === "servers" )
		refreshServers();
	poll();

	return {
		SetTab: setTab,
		Close: close,
		ToggleQueue: toggleQueue,
		CancelQueue: cancelQueue,
		ToggleModes: toggleModes,
		Warp: warp,
		Sit: sit,
		Stand: stand,
		CabinetJoin: cabinetJoin,
		SetServerSource: setServerSource,
		CyclePingFilter: cyclePingFilter,
		RefreshServers: refreshServers,
		JoinServer: joinServer,
		CreatePrivate: createPrivate,
		JoinPrivate: joinPrivate,
		CreateClub: createClub,
		JoinClub: joinClub,
		LeaveClub: leaveClub,
		SetRegion: setRegion,
		SetRoom: setRoom,
		Emote: emote,
		SetChatChan: setChatChan,
		SendChat: sendChat,
		LeaveHub: leaveHub
	};
} )();
