// Stiletto Online Hub — Hub Menu controller (layout/web/hub-menu.xml).
// A toolbar along the bottom of the 3D lounge with a pop-up per button, a chat
// panel and an on-screen keyboard; mockup G (hub-menu-alt-pad.xml) made live.
// Reads live state from fte_query("gethub"), fte_query("getflow") and
// fte_query("sb_list"), and acts through the same hub: / flow: requests as the
// drawer it replaced.
//
// Input, one layout for all devices:
//   Left/Right, d-pad    move along the toolbar (Up/Down in a pop-up's list)
//   Enter, A, click      open the focused button / do the row's main action
//   X, Y                 the row's other actions (shown in the pop-up footer)
//   Esc, B, click away   back out one step; from the bare toolbar, close
//   Q/E, LB/RB           previous / next button (chat: previous / next channel)
//   Tab, View            close the menu
// Text is typed on the on-screen keyboard, which also takes the keyboard.
var HubMenu = ( function ()
{
	var SND_NAV = "misc/menu1", SND_OK = "misc/menu2", SND_BACK = "misc/menu3";
	var CAB_IDS = [ "cab_01", "cab_02", "cab_03", "cab_04", "cab_05", "cab_06", "cab_07", "cab_08" ];
	var HERO_NAMES = {
		hero_vagrant: "Vagrant", hero_juliet: "Juliet", hero_motionblue: "Motionblue",
		hero_skipstream: "Skipstream", hero_archstiletto: "Archstiletto",
		hero_angel: "Angel", hero_beaumont: "Beaumont", hero_collier: "Collier",
		hero_clazy: "Clazy"
	};
	var BUTTONS = [
		{ id: "duel", lbl: "DUEL", icon: "duel" },
		{ id: "cabinets", lbl: "CABINETS", icon: "cabinets" },
		{ id: "servers", lbl: "SERVERS", icon: "servers" },
		{ id: "private", lbl: "PRIVATE", icon: "private", sep: true },
		{ id: "club", lbl: "CLUB", icon: "club" },
		{ id: "chat", lbl: "CHAT", icon: "chat" },
		{ id: "card", lbl: "CARD", icon: "card", sep: true },
		{ id: "emotes", lbl: "EMOTES", icon: "emotes" },
		{ id: "warp", lbl: "WARP", icon: "warp" },
		{ id: "menu", lbl: "MENU", icon: "menu" }
	];
	// the old drawer's tabs, still passed as ?tab= by the engine and the game
	var TAB_TO_BUTTON = { quickplay: "duel", servers: "servers", private: "private", clubs: "club",
		hub: "warp", card: "card", cabinet: "cabinets", inspect: "card" };
	var EMOTES = [ [ 1, "GGs!" ], [ 2, "Want to duel?" ], [ 3, "Meet in Sparring Pit!" ], [ 4, "Nice set!" ] ];
	var WARPS = [ [ "plaza", "CENTRAL PLAZA" ], [ "cabinets", "DUEL CABINETS" ], [ "servers", "SERVER WING" ],
		[ "sparring", "SPARRING PIT" ], [ "clubs", "CLUBS BOARD" ], [ "private", "PRIVATE GATE" ] ];
	var STRIP_X = 398, LB_W = 60, BTN_W = 96, SEP_W = 20, POP_W = 462, POP_ROWS = 8;
	var KEYROWS = [ "1234567890", "QWERTYUIOP", "ASDFGHJKL'", "ZXCVBNM,.?" ];

	var params = parseQuery();
	var hub = null, flowData = null, srvData = null;
	var focus = 0;              // toolbar button
	var pop = null;             // open pop-up: button id, or "inspect"
	var popArg = "";            // pop-up context (cabinet id, player relay id)
	var popFocus = 0, popKey = "", popRows = [];
	var chatOpen = false, chatChan = "room", chatKey = "";
	var entry = null;           // { title, text, max, upper, done }
	var keyFocus = 0;
	var pad = q( "cvar:in_lastdevice" ) === "1";
	var srvSource = "internet", srvMaxPing = 0;
	var searchStart = 0, noticeUntil = 0, askedCard = 0, askedInspect = 0;

	// --- helpers -------------------------------------------------------------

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
	function show( id, on ) { var p = $( id ); if ( p ) p.SetHasClass( "hidden", !on ); }
	function clear( p ) { p.RemoveAndDeleteChildren(); }
	function mk( type, parent, cls, text )
	{
		var o = { class: cls, hittest: "false" };
		if ( text !== undefined )
			o.text = text;
		return $.CreatePanel( type, parent, "", o );
	}
	function btn( parent, cls, fn, over )
	{
		var b = $.CreatePanel( "Button", parent, "", { class: cls } );
		if ( fn ) b.SetPanelEvent( "onactivate", fn );
		if ( over ) b.SetPanelEvent( "onmouseover", over );
		return b;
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
	function btnIndex( id ) { for ( var i = 0; i < BUTTONS.length; i++ ) if ( BUTTONS[ i ].id === id ) return i; return 0; }
	function btnX( i )
	{
		var x = STRIP_X + LB_W;
		for ( var j = 0; j < i; j++ ) x += BTN_W + ( BUTTONS[ j ].sep ? SEP_W : 0 );
		return x;
	}

	// --- prompts: pad or keyboard glyphs ------------------------------------

	var GLYPH_KB = { a: "enter", b: "esc", x: "x", y: "y", lb: "q", rb: "e", view: "tab",
		dpad: "up", up: "up", down: "down", left: "left", right: "right", back: "backspace", space: "space" };
	var GLYPH_PAD = { a: "a", b: "b", x: "x", y: "y", lb: "lb", rb: "rb", view: "view",
		dpad: "dpad", up: "dpad-up", down: "dpad-down", left: "dpad-left", right: "dpad-right", back: "x", space: "y" };
	function glyphSrc( g )
	{
		return pad ? "file://{images}/hub-icons/pad/" + ( GLYPH_PAD[ g ] || g ) + ".png"
			: "file://{images}/hub-icons/kb/" + ( GLYPH_KB[ g ] || g ) + ".png";
	}
	function glyph( parent, g, cls )
	{
		return $.CreatePanel( "Image", parent, "", { class: cls || "hm-g", src: glyphSrc( g ), hittest: "false" } );
	}
	function hints( parent, list )
	{
		clear( parent );
		list.forEach( function ( h )
		{
			if ( !h ) return;
			var p = mk( "Panel", parent, "hm-hint" );
			glyph( p, h[ 0 ] );
			mk( "Label", p, "hm-hint-lbl", h[ 1 ] );
		} );
	}
	function setDevice( isPad )
	{
		if ( isPad === pad ) return;
		pad = isPad;
		renderAll( true );
	}

	// --- actions (same requests as the old drawer) ---------------------------

	function close()
	{
		sound( SND_BACK );
		q( "hub:close" );
	}
	function queueMode( id )
	{
		if ( searching() )
		{
			if ( ( live().queue.playlist || "duel" ) === id )
				return cancelQueue();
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
		if ( !searching() ) return;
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
			if ( modes[ i ].id === id ) return String( modes[ i ].name || id ).toUpperCase();
		return String( id ).toUpperCase();
	}
	function warp( zone ) { sound( SND_OK ); q( "hub:warp:" + zone ); }
	function sit( cabId, seat ) { sound( SND_OK ); q( "hub:sit:" + cabId + ":" + seat ); }
	function stand() { sound( SND_BACK ); q( "hub:stand" ); }
	function cabinetJoin( cabId, mode )
	{
		sound( SND_OK );
		q( "hub:" + ( mode === "spectate" ? "spectate:" : "join_queue:" ) + cabId );
	}
	function refreshServers()
	{
		q( "sb_refresh:" + srvSource );
		srvData = json( q( "sb_list" ), srvData );
	}
	function joinServer( addr ) { if ( addr ) { sound( SND_OK ); q( "hub:server_join:" + addr ); } }
	function createPrivate( online ) { sound( SND_OK ); q( online ? "hub:private_create" : "hub:private_lan" ); }
	function joinPrivate( t )
	{
		t = String( t || "" ).replace( /\s+/g, "" );
		if ( !t )
		{
			flashNotice( "Enter a 6-character room code or host:port address.", 3 );
			return;
		}
		sound( SND_OK );
		q( "hub:private_join:" + t );
	}
	function createClub( tag, name, loc )
	{
		tag = String( tag || "" ).replace( /[^A-Za-z0-9]/g, "" ).toUpperCase().slice( 0, 5 );
		name = String( name || "" ).trim();
		loc = String( loc || "" ).trim().replace( /\|/g, " " );
		if ( tag.length < 2 || name.length < 2 )
		{
			flashNotice( "Enter a 2-5 letter tag and a Club name.", 3 );
			sound( SND_BACK );
			return;
		}
		var reg = ( hub && hub.region_id && hub.region_id !== "local" ) ? hub.region_id : "na-west";
		sound( SND_OK );
		q( "hub:club_create:" + tag + "|" + reg + "|" + loc + "|" + name.replace( /\|/g, " " ) );
	}
	function joinClub( id ) { sound( SND_OK ); q( "hub:club_join:" + id ); }
	function leaveClub() { sound( SND_BACK ); q( "hub:club_leave" ); }
	function setRegion( id ) { sound( SND_OK ); q( "hub:region:" + id ); }
	function setRoom( id ) { sound( SND_OK ); q( "hub:room:" + id ); }
	function emote( id, text ) { sound( SND_OK ); q( "hub:emote:" + id + ":" + text ); }
	function sendChat( text )
	{
		text = String( text || "" ).trim();
		if ( !text ) return;
		if ( chatChan === "club" && ( !hub || !hub.my_club_id ) )
		{
			flashNotice( "Join or create a Club first to use Club chat.", 3 );
			return;
		}
		q( "hub:chat:" + chatChan + ":" + text );
		sound( SND_OK );
	}
	function leaveHub() { sound( SND_BACK ); q( "hub:leave" ); }

	// --- navigation ----------------------------------------------------------

	function openButton( i )
	{
		focus = i;
		var id = BUTTONS[ i ].id;
		entry = null;
		if ( id === "chat" )
		{
			pop = null;
			chatOpen = true;
			chatKey = "";
		}
		else
		{
			chatOpen = false;
			pop = id;
			popArg = "";
			popFocus = 0;
			if ( id === "servers" )
				refreshServers();
		}
		popKey = "";
		sound( SND_OK );
		renderAll( true );
	}
	function closePop()
	{
		pop = null;
		popKey = "";
		renderAll( true );
	}
	function back()
	{
		if ( entry ) { entry = null; sound( SND_BACK ); renderAll( true ); return; }
		if ( pop ) { sound( SND_BACK ); closePop(); return; }
		if ( chatOpen ) { chatOpen = false; sound( SND_BACK ); renderAll( true ); return; }
		close();
	}
	function moveFocus( d, keepOpen )
	{
		focus = ( focus + d + BUTTONS.length ) % BUTTONS.length;
		sound( SND_NAV );
		if ( keepOpen && ( pop || chatOpen ) )
			openButton( focus );
		else
			renderBar();
	}

	// --- toolbar -------------------------------------------------------------

	function renderBar()
	{
		var online = !!( hub && hub.connected );
		$( "#StatusDot" ).SetHasClass( "is-online", online );
		var rname = ( hub && hub.room_name ) || "Online Hub";
		if ( hub && hub.sparring ) rname += "  ·  SPARRING PIT";
		var rtt = ( hub && hub.rtt > 0 ) ? ( "  ·  " + hub.rtt + " MS" ) : "";
		$( "#RoomPill" ).text = online ? ( rname + rtt ).toUpperCase() : "CONNECTING...";

		var isQ = searching();
		var strip = $( "#Strip" );
		clear( strip );
		var lb = btn( strip, "hm-arrow", function () { moveFocus( -1, true ); } );
		glyph( lb, "lb" );
		BUTTONS.forEach( function ( b, i )
		{
			var open = ( pop === b.id || ( pop === "inspect" && b.id === "card" ) || ( chatOpen && b.id === "chat" ) );
			var cls = "hm-sc" + ( b.sep ? " is-sep" : "" ) + ( !entry && !open && i === focus && !pop && !chatOpen ? " is-focus" : "" ) +
				( open ? " is-open" : "" ) + ( ( pop || chatOpen || entry ) && !open ? " is-dim" : "" );
			var p = btn( strip, cls, function () { if ( entry ) return; if ( pop === b.id || ( chatOpen && b.id === "chat" ) ) back(); else openButton( i ); },
				function () { if ( !pop && !chatOpen && !entry && focus !== i ) { focus = i; setDevice( false ); renderBar(); } } );
			if ( isQ && b.id === "duel" )
				mk( "Label", p, "hm-ico-time", fmtTime( ( Date.now() - searchStart ) / 1000 ) );
			else
				$.CreatePanel( "Image", p, "", { class: "hm-ico", src: "file://{images}/hub-icons/" + b.icon + ".svg", hittest: "false" } );
			mk( "Label", p, "hm-sc-lbl", b.lbl );
			var badge = b.id === "club" && hub && hub.my_club_id ? onlineClubmates() : 0;
			if ( badge )
				mk( "Label", p, "hm-badge", String( badge ) );
		} );
		var rb = btn( strip, "hm-arrow", function () { moveFocus( 1, true ); } );
		glyph( rb, "rb" );

		hints( $( "#BarHints" ), pop || chatOpen || entry ? [ [ "view", "CLOSE" ] ] :
			[ [ "a", "OPEN" ], [ "b", "CLOSE" ] ] );
	}
	function onlineClubmates()
	{
		var n = 0, me = q( "cvar:name" ) || "";
		( ( hub && hub.club_members ) || [] ).forEach( function ( m )
		{
			if ( m.club_id === hub.my_club_id && m.room_id && m.name !== me ) n++;
		} );
		return n;
	}

	function renderQueue()
	{
		var isQ = searching();
		if ( isQ && !searchStart ) searchStart = Date.now();
		if ( !isQ ) searchStart = 0;
		show( "#QueuePill", isQ );
		if ( isQ )
		{
			$( "#QueueText" ).text = modeName( live().queue.playlist || "duel" ) + "  " + fmtTime( ( Date.now() - searchStart ) / 1000 );
			$( "#QueueGlyph" ).SetImage( glyphSrc( "x" ) );
		}
		var found = !!( flowData && flowData.match_age < 10 && !flowData.setgame && live().match );
		show( "#Found", found );
		if ( noticeUntil && Date.now() > noticeUntil )
		{
			noticeUntil = 0;
			show( "#Notice", false );
		}
	}

	// --- pop-ups -------------------------------------------------------------
	// A row: { title, sub, a: [label, fn], x: [label, fn], y: [label, fn], head, off }
	// head rows are section labels and take no focus.

	function findStation( id )
	{
		var sts = ( hub && hub.stations ) || [];
		for ( var i = 0; i < sts.length; i++ )
			if ( sts[ i ].id === id ) return sts[ i ];
		return null;
	}
	function cabinetRow( cid, n )
	{
		var st = findStation( cid );
		var state = st ? ( st.state || 0 ) : 0;
		var s0 = st ? ( st.seat0 || "" ) : "", s1 = st ? ( st.seat1 || "" ) : "";
		var myName = q( "cvar:name" ) || "";
		var myCab = ( hub && hub.seated_station ) || "";
		var mine = ( myCab === cid ) || ( myName && ( s0 === myName || s1 === myName ) );
		var r = { title: "DUEL CABINET #" + n, id: cid };
		if ( state >= 2 )
		{
			r.sub = "In match: " + s0 + " vs " + s1;
			r.a = [ "JOIN QUEUE", function () { cabinetJoin( cid, "queue" ); } ];
			r.x = [ "SPECTATE", function () { cabinetJoin( cid, "spectate" ); } ];
		}
		else if ( mine )
		{
			r.sub = "Seated here, waiting for an opponent";
			r.a = [ "STAND UP", function () { stand(); } ];
		}
		else
		{
			var seat = ( state === 1 && s0 ) ? 1 : 0;
			r.sub = state === 1 ? ( "1/2 waiting: " + ( s0 || s1 ) ) : "Open, 2 seats free";
			r.a = [ state === 1 ? "CHALLENGE" : "SIT", function () { sit( cid, seat ); } ];
		}
		return r;
	}
	function serverRows()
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
		rows.sort( function ( a, b ) { return ( a.ping >= 0 ? a.ping : 9999 ) - ( b.ping >= 0 ? b.ping : 9999 ); } );
		var kioskMap = {};
		( ( hub && hub.kiosks ) || [] ).forEach( function ( k ) { kioskMap[ k.addr ] = k.slot + 1; } );
		return rows.slice( 0, 24 ).map( function ( s )
		{
			var ping = ( typeof s.ping === "number" && s.ping >= 0 ) ? s.ping + " ms" : "--";
			var addr = String( s.addr || "" );
			return {
				title: ( kioskMap[ addr ] ? "[KIOSK #" + kioskMap[ addr ] + "] " : "" ) + String( s.name || addr ),
				sub: String( s.map || "?" ) + "  ·  " + String( s.gametype || s.mode || "duel" ) + "  ·  " + ( s.players || 0 ) + "/" + ( s.max || 0 ) + "  ·  " + ping,
				a: [ "JOIN", function () { joinServer( addr ); } ]
			};
		} );
	}

	function buildPop()
	{
		var rows = [], head = "", body = null;
		var srcFlip = [ srvSource === "lan" ? "INTERNET" : "LAN", function () { srvSource = srvSource === "lan" ? "internet" : "lan"; sound( SND_NAV ); refreshServers(); popKey = ""; } ];
		var pingCycle = [ "PING", function () { srvMaxPing = srvMaxPing === 0 ? 60 : ( srvMaxPing === 60 ? 120 : 0 ); sound( SND_NAV ); popKey = ""; } ];
		if ( pop === "duel" )
		{
			head = "MATCHMAKING";
			var qid = searching() ? ( live().queue.playlist || "duel" ) : "";
			var modeRow = function ( id, title, sub )
			{
				return { title: title, sub: qid === id ? "Searching  ·  " + fmtTime( ( Date.now() - searchStart ) / 1000 ) : sub,
					a: [ qid === id ? "CANCEL" : "QUEUE", function () { queueMode( id ); } ], off: qid && qid !== id };
			};
			rows.push( modeRow( "duel", "CASUAL DUEL (1V1)", "First to 2, rematch after" ) );
			playlists().filter( function ( p ) { return p.id !== "duel"; } ).forEach( function ( p )
			{
				rows.push( modeRow( p.id, modeName( p.id ), p.description || ( p.id === "2v2" ? "Two teams of two" : "" ) ) );
			} );
			rows.push( { title: "SPARRING PIT", sub: "Free practice while you wait", a: [ "WARP", function () { warp( "sparring" ); } ] } );
		}
		else if ( pop === "cabinets" )
		{
			head = "DUEL CABINETS  ·  UNRECORDED CASUAL SETS";
			CAB_IDS.forEach( function ( cid, i ) { rows.push( cabinetRow( cid, i + 1 ) ); } );
		}
		else if ( pop === "servers" )
		{
			var sr = serverRows();
			head = ( srvSource === "lan" ? "LAN" : "INTERNET" ) + "  ·  " + ( srvMaxPing ? "UNDER " + srvMaxPing + " MS" : "ALL PINGS" ) + "  ·  " + sr.length + " SERVER" + ( sr.length === 1 ? "" : "S" );
			rows = sr;
			if ( !rows.length )
				rows.push( { title: "NO MATCHING SERVERS", sub: "Change the source or the ping filter", off: true } );
			rows.forEach( function ( r ) { r.x = srcFlip; r.y = pingCycle; } );
		}
		else if ( pop === "private" )
		{
			head = "PRIVATE ROOMS";
			rows.push( { title: "CREATE ONLINE ROOM", sub: "Pre-game lobby with a 6-character room code", a: [ "CREATE", function () { createPrivate( true ); } ] } );
			rows.push( { title: "CREATE LAN LOBBY", sub: "Local network only", a: [ "CREATE", function () { createPrivate( false ); } ] } );
			rows.push( { title: "JOIN BY CODE OR ADDRESS", sub: "ABCD12 or 127.0.0.1:27501", a: [ "ENTER", function ()
			{
				openEntry( "ROOM CODE OR ADDRESS", 64, true, function ( t ) { joinPrivate( t ); } );
			} ] } );
		}
		else if ( pop === "club" )
		{
			var clubs = ( hub && hub.clubs ) || [];
			var myCid = ( hub && hub.my_club_id ) || 0;
			var myClub = null;
			clubs.forEach( function ( c ) { if ( c.id === myCid ) myClub = c; } );
			if ( myClub )
			{
				head = "[" + myClub.tag + "] " + String( myClub.name ).toUpperCase() + "  ·  " + ( myClub.members || 1 ) + " MEMBERS";
				( ( hub && hub.club_members ) || [] ).forEach( function ( cm )
				{
					if ( cm.club_id !== myCid ) return;
					var other = cm.room_id && hub && cm.room_id !== hub.room_id;
					rows.push( { title: cm.name || "Member", initial: ( cm.name || "?" ).charAt( 0 ).toUpperCase(),
						sub: cm.room_id ? ( cm.room_name || ( "Shard #" + cm.room_id ) ) : "Offline",
						a: other ? [ "WARP", ( function ( rid ) { return function () { setRoom( rid ); }; } )( cm.room_id ) ] : null } );
				} );
				rows.push( { head: "CLUB" } );
				rows.push( { title: "CLUB CHAT", a: [ "OPEN", function () { chatChan = "club"; openButton( btnIndex( "chat" ) ); } ] } );
				rows.push( { title: "LEAVE CLUB", a: [ "LEAVE", function () { leaveClub(); } ] } );
			}
			else
			{
				head = "PROXIMITY CLUBS";
				rows.push( { title: "CREATE A CLUB", sub: "Tag, name and local scene", a: [ "CREATE", function ()
				{
					openEntry( "CLUB TAG (2-5 LETTERS)", 5, true, function ( tag )
					{
						openEntry( "CLUB NAME", 32, false, function ( name )
						{
							openEntry( "LOCAL SCENE (E.G. SOCAL, PNW, LONDON)", 32, false, function ( loc ) { createClub( tag, name, loc ); } );
						} );
					} );
				} ] } );
				rows.push( { head: "NEARBY CLUBS" } );
				if ( !clubs.length )
					rows.push( { title: "NO CLUBS YET", sub: "Create the first local Club", off: true } );
				clubs.forEach( function ( cl )
				{
					var bits = [ cl.region_id || "" ];
					if ( cl.locale ) bits.push( cl.locale );
					if ( cl.same_region ) bits.push( "nearby" );
					if ( cl.online_members ) bits.push( cl.online_members + " online" );
					bits.push( ( cl.members || 0 ) + " members" );
					rows.push( { title: "[" + cl.tag + "] " + cl.name, sub: bits.filter( Boolean ).join( "  ·  " ),
						a: [ "JOIN", ( function ( id ) { return function () { joinClub( id ); }; } )( cl.id ) ] } );
				} );
			}
		}
		else if ( pop === "card" )
		{
			head = "FIGHTER CARD";
			body = cardBody;
		}
		else if ( pop === "inspect" )
		{
			head = "PLAYER";
			body = inspectBody;
			rows.push( { title: "HOST PRIVATE ROOM", sub: "Send them the room code", a: [ "CREATE", function () { createPrivate( true ); } ] } );
		}
		else if ( pop === "emotes" )
		{
			head = "STAMPS";
			EMOTES.forEach( function ( e ) { rows.push( { title: e[ 1 ], a: [ "SEND", function () { emote( e[ 0 ], e[ 1 ] ); } ] } ); } );
		}
		else if ( pop === "warp" )
		{
			head = "FAST TRAVEL";
			WARPS.forEach( function ( w ) { rows.push( { title: w[ 1 ], a: [ "WARP", function () { warp( w[ 0 ] ); } ] } ); } );
			var rms = ( hub && hub.rooms ) || [];
			if ( rms.length ) rows.push( { head: "SHARDS" } );
			rms.forEach( function ( rm )
			{
				var here = hub && rm.id === hub.room_id;
				rows.push( { title: rm.name, sub: ( rm.players || 0 ) + " / " + ( rm.capacity || 48 ) + " players" + ( here ? "  ·  you are here" : "" ),
					a: here ? null : [ "WARP", function () { setRoom( rm.id ); } ] } );
			} );
		}
		else if ( pop === "menu" )
		{
			head = "ONLINE HUB";
			var regs = ( hub && hub.regions ) || [];
			if ( regs.length ) rows.push( { head: "REGION" } );
			regs.forEach( function ( r )
			{
				var here = hub && r.id === hub.region_id;
				rows.push( { title: r.name, sub: ( r.rtt >= 0 ? r.rtt + " ms" : "" ) + ( here ? ( r.rtt >= 0 ? "  ·  " : "" ) + "current" : "" ),
					a: here ? null : [ "SWITCH", function () { setRegion( r.id ); } ] } );
			} );
			if ( regs.length ) rows.push( { head: "" } );
			rows.push( { title: "CLOSE MENU", a: [ "CLOSE", function () { close(); } ] } );
			rows.push( { title: "LEAVE ONLINE HUB", sub: "Back to the title menu", a: [ "LEAVE", function () { leaveHub(); } ] } );
		}
		return { head: head, rows: rows, body: body };
	}

	function focusable( r ) { return r && !r.head && !r.off && ( r.a || r.x || r.y ); }
	function fixPopFocus( d )
	{
		var n = popRows.length;
		if ( !n ) return;
		popFocus = Math.max( 0, Math.min( n - 1, popFocus ) );
		for ( var k = 0; k < n && !focusable( popRows[ popFocus ] ); k++ )
			popFocus = Math.max( 0, Math.min( n - 1, popFocus + ( d || 1 ) ) );
		if ( !focusable( popRows[ popFocus ] ) )
			for ( var i = 0; i < n; i++ ) if ( focusable( popRows[ i ] ) ) { popFocus = i; break; }
	}

	function renderPop( force )
	{
		var p = $( "#Pop" );
		show( "#Pop", !!pop && !entry );
		if ( !pop ) { clear( p ); popKey = ""; return; }
		var built = buildPop();
		popRows = built.rows;
		fixPopFocus( 1 );
		var key = JSON.stringify( [ built.head, popRows, popFocus, pad, pop === "card" || pop === "inspect" ? live().cards : 0,
			pop === "inspect" ? hub && hub.avatars : 0 ] );
		if ( !force && key === popKey ) return;
		popKey = key;
		clear( p );
		mk( "Label", p, "hm-pop-head", built.head );
		if ( built.body ) built.body( p );

		// a window of rows around the focus
		var first = 0;
		if ( popRows.length > POP_ROWS )
			first = Math.max( 0, Math.min( popRows.length - POP_ROWS, popFocus - Math.floor( POP_ROWS / 2 ) ) );
		if ( first > 0 ) mk( "Label", p, "hm-more", "▲  " + first + " MORE" );
		popRows.slice( first, first + POP_ROWS ).forEach( function ( r, k )
		{
			var i = first + k;
			if ( r.head !== undefined ) { mk( "Label", p, "hm-pop-sec", r.head ); return; }
			var row = btn( p, "hm-row" + ( i === popFocus && focusable( r ) ? " is-focus" : "" ) + ( r.off ? " is-off" : "" ),
				function () { if ( focusable( r ) ) { popFocus = i; doRow( "a" ); } },
				function () { if ( focusable( r ) && popFocus !== i ) { popFocus = i; setDevice( false ); popKey = ""; renderPop(); } } );
			if ( r.initial )
			{
				var h = mk( "Panel", row, "hm-head" );
				mk( "Label", h, "", r.initial );
			}
			var tx = mk( "Panel", row, "hm-row-text" );
			mk( "Label", tx, "hm-row-title" + ( r.sub ? "" : " is-single" ), r.title );
			if ( r.sub ) mk( "Label", tx, "hm-row-sub", r.sub );
			[ "x", "a" ].forEach( function ( w )
			{
				if ( !r[ w ] || ( w === "x" && pop === "servers" ) ) return;
				var c = btn( row, "hm-act" + ( w === "a" ? " is-primary" : "" ), function () { popFocus = i; doRow( w ); } );
				mk( "Label", c, "", r[ w ][ 0 ] );
			} );
		} );
		if ( first + POP_ROWS < popRows.length ) mk( "Label", p, "hm-more", "▼  " + ( popRows.length - first - POP_ROWS ) + " MORE" );

		var f = popRows[ popFocus ] || {};
		var foot = mk( "Panel", p, "hm-pop-foot" );
		hints( foot, [ focusable( f ) && f.a ? [ "a", f.a[ 0 ] ] : null, f.x ? [ "x", f.x[ 0 ] ] : null,
			f.y ? [ "y", f.y[ 0 ] ] : null, [ "b", "BACK" ] ] );

		var anchor = pop === "inspect" ? btnIndex( "card" ) : btnIndex( pop );
		var x = Math.max( 24, Math.min( 1920 - POP_W - 24, btnX( anchor ) + BTN_W / 2 - POP_W / 2 ) );
		p.style.transform = "translate3d( " + x + "px, 0px, 0px )";
	}

	function doRow( which )
	{
		var r = popRows[ popFocus ];
		if ( !focusable( r ) || !r[ which ] ) return;
		r[ which ][ 1 ]();
		popKey = "";
		renderAll( false );
	}

	function stat( parent, num, lbl )
	{
		var s = mk( "Panel", parent, "hm-stat" );
		mk( "Label", s, "hm-stat-num", num );
		mk( "Label", s, "hm-stat-lbl", lbl );
	}
	function cardBody( p )
	{
		var l = live();
		if ( l.connected && l.id && askedCard !== l.id ) { askedCard = l.id; q( "flow:card:" + l.id ); }
		var c = ( l.cards && l.id ) ? l.cards[ String( l.id ) ] : null;
		var none = !c || c.none;
		mk( "Label", p, "hm-card-name", none ? ( q( "cvar:name" ) || "Fighter" ) : ( c.name || "Fighter" ) );
		var st = mk( "Panel", p, "hm-stats" );
		stat( st, none ? "0" : String( c.active_days || 0 ), "ACTIVE DAYS" );
		stat( st, none ? "0" : String( c.sets || 0 ), "SETS" );
		stat( st, none ? "0 - 0" : ( c.wins || 0 ) + " - " + ( c.losses || 0 ), "WON - LOST" );
		stat( st, none ? "-" : ( c.sets ? c.completion : 100 ) + "%", "COMPLETION" );
		if ( !none && c.form )
		{
			var fr = mk( "Panel", p, "hm-form" );
			String( c.form ).split( "" ).forEach( function ( ch ) { mk( "Label", mk( "Panel", fr, ch ), "", ch ); } );
		}
		mk( "Label", p, "hm-card-sub", none ? "Play Quick Play sets to build your Fighter Card."
			: "Most played: " + ( ( c.heroes || [] ).map( function ( h ) { return heroName( h.id ) + " (" + h.sets + ")"; } ).join( "  ·  " ) || "-" ) );
		var bits = [];
		if ( !none && c.runbacks ) bits.push( c.runbacks + " runbacks" );
		if ( !none && c.quits ) bits.push( c.quits + " quits" );
		if ( bits.length ) mk( "Label", p, "hm-card-sub", bits.join( "  ·  " ) );
	}
	function inspectBody( p )
	{
		var rid = parseInt( popArg, 10 ) || 0;
		if ( rid && rid !== askedInspect ) { askedInspect = rid; q( "flow:card:" + rid ); }
		var av = null;
		( ( hub && hub.avatars ) || [] ).forEach( function ( a ) { if ( a.relay_id === rid ) av = a; } );
		mk( "Label", p, "hm-card-name", av ? ( ( av.tag ? "[" + av.tag + "] " : "" ) + av.name ) : ( "Fighter #" + rid ) );
		if ( av ) mk( "Label", p, "hm-card-sub", "Hero: " + heroName( av.hero ) + ( ( av.flags & 4 ) ? "  ·  In Sparring Pit" : "  ·  In Lounge" ) );
		var c = ( live().cards && rid ) ? live().cards[ String( rid ) ] : null;
		var st = mk( "Panel", p, "hm-stats" );
		stat( st, c && !c.none ? String( c.sets || 0 ) : "0", "SETS" );
		stat( st, c && !c.none ? ( c.wins || 0 ) + " - " + ( c.losses || 0 ) : "0 - 0", "WON - LOST" );
		mk( "Label", p, "hm-card-sub", c && c.heroes && c.heroes.length
			? "Most played: " + c.heroes.map( function ( h ) { return heroName( h.id ) + " (" + h.sets + ")"; } ).join( "  ·  " )
			: "No recorded Quick Play sets yet." );
	}

	// --- chat ----------------------------------------------------------------

	var QUICK = [ [ "up", 0, 262, 12 ], [ "right", 1, 344, 80 ], [ "down", 2, 228, 146 ], [ "left", 3, 104, 80 ] ];

	function renderChat( force )
	{
		show( "#Chat", chatOpen && !entry );
		if ( !chatOpen ) { chatKey = ""; return; }
		var inClub = !!( hub && hub.my_club_id );
		if ( !inClub ) chatChan = "room";
		var msgs = ( hub && hub.messages ) || [];
		var prefix = chatChan === "club" ? "club:" : "room:";
		var lines = msgs.filter( function ( m ) { return String( m.channel || "" ).indexOf( prefix ) === 0; } ).slice( -10 );
		var key = JSON.stringify( [ chatChan, lines, pad, inClub ] );
		if ( !force && key === chatKey ) return;
		chatKey = key;

		var tabs = $( "#ChatTabs" );
		clear( tabs );
		glyph( btn( tabs, "hm-arrow", function () { setChan( "room" ); } ), "lb" );
		var t1 = btn( tabs, "hm-tab" + ( chatChan === "room" ? " is-on" : "" ), function () { setChan( "room" ); } );
		mk( "Label", t1, "", ( ( hub && hub.room_name ) || "LOUNGE" ).toUpperCase() );
		var t2 = btn( tabs, "hm-tab" + ( chatChan === "club" ? " is-on" : "" ) + ( inClub ? "" : " is-off" ), function () { setChan( "club" ); } );
		mk( "Label", t2, "", "CLUB" );
		glyph( btn( tabs, "hm-arrow", function () { setChan( "club" ); } ), "rb" );

		var log = $( "#ChatLog" );
		clear( log );
		var me = q( "cvar:name" ) || "";
		if ( !lines.length )
			mk( "Label", mk( "Panel", log, "hm-line" ), "hm-msg is-sys", "No messages yet." );
		lines.forEach( function ( m )
		{
			var r = mk( "Panel", log, "hm-line" );
			var who = ( m.tag ? "[" + m.tag + "] " : "" ) + ( m.sender || "Player" );
			mk( "Label", r, "hm-who" + ( m.sender === me ? " is-me" : ( chatChan === "club" ? " is-club" : "" ) ), who );
			mk( "Label", r, "hm-msg", String( m.text || "" ) );
		} );

		var qk = $( "#Quick" );
		clear( qk );
		mk( "Label", qk, "hm-quick-head", "QUICK CHAT" );
		if ( pad )
			glyph( qk, "dpad", "hm-quick-dpad" );
		QUICK.forEach( function ( o )
		{
			var e = EMOTES[ o[ 1 ] ];
			var b = btn( qk, "hm-quick-opt", function () { emote( e[ 0 ], e[ 1 ] ); } );
			b.style.transform = "translate3d( " + o[ 2 ] + "px, " + o[ 3 ] + "px, 0px )";
			if ( !pad ) glyph( b, o[ 0 ], "hm-g-sm" );
			mk( "Label", b, "hm-quick-lbl", e[ 1 ].toUpperCase() );
		} );
		hints( $( "#ChatHints" ), [ [ "a", "TYPE" ], [ "lb", "CHANNEL" ], [ "b", "CLOSE" ] ] );
	}
	function setChan( ch )
	{
		if ( ch === "club" && !( hub && hub.my_club_id ) )
		{
			flashNotice( "Join or create a Club first to use Club chat.", 3 );
			return;
		}
		chatChan = ch;
		sound( SND_NAV );
		renderChat( true );
	}
	function chatEntry( first )
	{
		openEntry( "SAY IN " + ( chatChan === "club" ? "CLUB" : ( ( hub && hub.room_name ) || "LOUNGE" ).toUpperCase() ), 140, false,
			function ( t ) { sendChat( t ); }, first );
	}

	// --- on-screen keyboard --------------------------------------------------

	function openEntry( title, max, upper, done, first )
	{
		entry = { title: title, text: first || "", max: max, upper: upper, done: done };
		keyFocus = 0;
		renderAll( true );
	}
	function keyList()
	{
		var rows = KEYROWS.map( function ( r ) { return r.split( "" ); } );
		rows.push( [ "SPACE", "DELETE", "DONE" ] );
		return rows;
	}
	function typeChar( ch )
	{
		if ( !entry || entry.text.length >= entry.max ) return;
		entry.text += entry.upper ? ch.toUpperCase() : ch;
		renderEntry();
	}
	function entryKey( k )
	{
		if ( k === "SPACE" ) typeChar( " " );
		else if ( k === "DELETE" ) { entry.text = entry.text.slice( 0, -1 ); renderEntry(); }
		else if ( k === "DONE" ) entryDone();
		else typeChar( entry.upper ? k : k.toLowerCase() );
	}
	function entryDone()
	{
		var e = entry;
		entry = null;
		renderAll( true );
		if ( e && e.done ) e.done( e.text );
		renderAll( true );
	}
	function renderEntry()
	{
		show( "#Entry", !!entry );
		if ( !entry ) return;
		$( "#EntryTitle" ).text = entry.title;
		$( "#EntryText" ).text = entry.text + "_";
		var keys = $( "#Keys" );
		clear( keys );
		var idx = 0;
		keyList().forEach( function ( r )
		{
			var row = mk( "Panel", keys, "hm-keyrow" );
			r.forEach( function ( k )
			{
				var i = idx++;
				var b = btn( row, "hm-key" + ( k.length > 1 ? " is-wide" : "" ) + ( pad && i === keyFocus ? " is-focus" : "" ),
					function () { keyFocus = i; entryKey( k ); },
					function () { if ( pad ) return; keyFocus = i; } );
				mk( "Label", b, "", k.length > 1 || entry.upper ? k : k.toLowerCase() );
			} );
		} );
		hints( $( "#EntryHints" ), pad ? [ [ "a", "TYPE" ], [ "back", "DELETE" ], [ "space", "SPACE" ], [ "b", "CANCEL" ] ]
			: [ [ "a", "DONE" ], [ "back", "DELETE" ], [ "b", "CANCEL" ] ] );
	}
	function moveKey( dx, dy )
	{
		var rows = keyList(), r = 0, c = 0, idx = 0;
		for ( var i = 0; i < rows.length; i++ )
		{
			if ( keyFocus < idx + rows[ i ].length ) { r = i; c = keyFocus - idx; break; }
			idx += rows[ i ].length;
		}
		if ( dy )
		{
			var nr = ( r + dy + rows.length ) % rows.length;
			// the bottom row has three wide keys under ten narrow ones
			if ( rows[ nr ].length !== rows[ r ].length )
				c = rows[ nr ].length < rows[ r ].length ? Math.min( 2, Math.floor( c / 3.4 ) ) : Math.min( 9, Math.round( c * 3.4 + 1 ) );
			r = nr;
		}
		c = ( c + dx + rows[ r ].length ) % rows[ r ].length;
		var n = 0;
		for ( var j = 0; j < r; j++ ) n += rows[ j ].length;
		keyFocus = n + c;
		sound( SND_NAV );
		renderEntry();
	}

	// --- keys ----------------------------------------------------------------

	function onKey( e )
	{
		if ( !e || !e.down ) return;
		var k = e.key || "", b = String( e.bind || "" ).toUpperCase();
		var isPad = /^GP_|^JOY|^AUX/.test( b );
		if ( b && b.indexOf( "MOUSE" ) !== 0 ) setDevice( isPad );
		var up = k === "ArrowUp" || b === "GP_DPAD_UP";
		var down = k === "ArrowDown" || b === "GP_DPAD_DOWN";
		var left = k === "ArrowLeft" || b === "GP_DPAD_LEFT";
		var right = k === "ArrowRight" || b === "GP_DPAD_RIGHT";
		var ok = k === "Enter" || b === "GP_A";
		var cancel = k === "Escape" || b === "GP_B";
		var lb = b === "GP_LSHOULDER" || b === "GP_LB";
		var rb = b === "GP_RSHOULDER" || b === "GP_RB";
		var gx = b === "GP_X", gy = b === "GP_Y";
		// keys only go through this handler (Tab would move Panorama's focus)
		$.GetContextPanel().SetFocus();

		if ( entry )
		{
			if ( cancel ) back();
			else if ( k === "Enter" ) entryDone();
			else if ( k === "Backspace" || gx ) entryKey( "DELETE" );
			else if ( gy ) entryKey( "SPACE" );
			else if ( b === "GP_A" ) entryKey( keyList().reduce( function ( a, r ) { return a.concat( r ); }, [] )[ keyFocus ] );
			else if ( up || down || left || right ) { if ( !pad ) setDevice( true ); moveKey( left ? -1 : ( right ? 1 : 0 ), up ? -1 : ( down ? 1 : 0 ) ); }
			else if ( k.length === 1 ) typeChar( k );
			return;
		}
		if ( k === "Tab" || b === "GP_VIEW" ) { close(); return; }
		if ( cancel ) { back(); return; }

		if ( chatOpen )
		{
			if ( lb || k === "q" || k === "Q" ) setChan( "room" );
			else if ( rb || k === "e" || k === "E" ) setChan( "club" );
			else if ( up || right || down || left )
			{
				var d = up ? 0 : ( right ? 1 : ( down ? 2 : 3 ) );
				emote( EMOTES[ d ][ 0 ], EMOTES[ d ][ 1 ] );
			}
			else if ( ok || gy ) chatEntry( "" );
			else if ( !isPad && k.length === 1 && k !== " " ) chatEntry( k );
			return;
		}
		if ( pop )
		{
			if ( up || down )
			{
				var n = popRows.length, d2 = up ? -1 : 1, i = popFocus;
				for ( var s = 0; s < n; s++ )
				{
					i = ( i + d2 + n ) % n;
					if ( focusable( popRows[ i ] ) ) break;
				}
				if ( focusable( popRows[ i ] ) && i !== popFocus ) { popFocus = i; sound( SND_NAV ); popKey = ""; renderPop(); }
			}
			else if ( left || right || lb || rb || k === "q" || k === "Q" || k === "e" || k === "E" )
				moveFocus( left || lb || k === "q" || k === "Q" ? -1 : 1, true );
			else if ( ok ) doRow( "a" );
			else if ( gx || k === "x" || k === "X" ) doRow( "x" );
			else if ( gy || k === "y" || k === "Y" ) doRow( "y" );
			return;
		}
		if ( left || lb || k === "q" || k === "Q" ) moveFocus( -1, false );
		else if ( right || rb || k === "e" || k === "E" ) moveFocus( 1, false );
		else if ( ok || up ) openButton( focus );
		else if ( ( gx || k === "x" || k === "X" ) && searching() ) cancelQueue();
	}

	// --- frame ---------------------------------------------------------------

	function renderAll( force )
	{
		renderBar();
		renderQueue();
		renderPop( force );
		renderChat( force );
		renderEntry();
	}

	var lastBarKey = "";
	function poll()
	{
		hub = json( q( "gethub" ), hub );
		flowData = json( q( "getflow" ), flowData );
		if ( pop === "servers" )
			srvData = json( q( "sb_list" ), srvData );
		renderQueue();
		var bk = JSON.stringify( [ hub && hub.connected, hub && hub.room_name, hub && hub.rtt, hub && hub.sparring, searching(),
			searching() ? Math.floor( ( Date.now() - searchStart ) / 1000 ) : 0, hub && hub.my_club_id, onlineClubmates() ] );
		if ( bk !== lastBarKey ) { lastBarKey = bk; renderBar(); }
		renderPop( false );
		renderChat( false );
		$.Schedule( 0.25, poll );
	}

	Bulwark.On( "key", onKey );

	// opened for a tab (TAB / View = the bare toolbar on Duel; a walk-up = that pop-up)
	( function ()
	{
		var tab = params.tab || "quickplay";
		focus = btnIndex( TAB_TO_BUTTON[ tab ] || "duel" );
		if ( tab !== "quickplay" && TAB_TO_BUTTON[ tab ] )
		{
			pop = tab === "inspect" ? "inspect" : BUTTONS[ focus ].id;
			popArg = params.arg || "";
			if ( pop === "servers" ) refreshServers();
			if ( tab === "cabinet" && popArg )
				popFocus = Math.max( 0, CAB_IDS.indexOf( popArg ) );
		}
	} )();
	hub = json( q( "gethub" ), hub );
	flowData = json( q( "getflow" ), flowData );
	renderAll( true );
	poll();

	return {
		Back: back,
		Close: close,
		CancelQueue: cancelQueue,
		Open: function ( id, arg )
		{
			// tests and the game: HubMenu.Open('cabinets'), Open('inspect', relayId), Open('chat')
			if ( id === "inspect" ) { pop = "inspect"; popArg = String( arg || "" ); popFocus = 0; chatOpen = false; entry = null; renderAll( true ); return; }
			openButton( btnIndex( id ) );
		},
		Type: function ( title ) { openEntry( title || "SAY IN LOUNGE", 140, false, function ( t ) { sendChat( t ); } ); },
		SetPad: function ( on ) { setDevice( !!on ); }
	};
} )();
