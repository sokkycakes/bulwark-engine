// The party lobby on the real lobby (layout/lobby/live.xml, docs/spec/
// ui-lobby.md): the lobby template's looks (lobby-kit.js, odst/reach/
// mythic.css) with every row, flyout, card and prompt tied to LobbyModel.
//
// lobby_style picks the look: "combined" (Reach's screen with ODST's tall
// nameplate for the local player), "reach", "odst" or "mythic". A look is
// one entry of LOOKS: class names for the stylesheets and the few numbers
// code needs. ISC, see LICENSE.
var LobbyLive = ( function ()
{
	var K = LobbyKit, M = LobbyModel, make = K.make, label = K.label;

	var REACH = {
		page: "look-reach", block: "rc-block", title: "rc-title", info: "rc-privacy", status: "rc-status", count: "rc-countdown",
		image: "rc-map", help: "rc-help", hints: "rc-hints", lines: [ 393 ],
		row: "rc-row", label: "rc-label", value: "rc-value", rows: [ 395, 423, 451, 479, 507, 535 ],
		// a flyout: its tab over the row, the grey list, the dark column
		fly: { tab: 214, list: 440, col: 700, end: 980, step: 26, inset: 1, top: 96, bottom: 660 },
		slides: true
	};
	var ODST = {
		page: "look-odst", canvas: true, channel: "od-channel", block: "lk-layer lk-slide", title: "od-title", info: "ll-od-info",
		status: "od-status", image: "od-image", help: "ll-od-help", hints: "od-hints", lines: [ 83, 136, 238, 270, 549, 602 ],
		row: "od-row", label: "od-label", value: "od-value", rows: [ 85, 110, 138, 163, 188, 242 ], colon: true,
		fly: { tab: 73, list: 304, col: 580, end: 856, step: 25, inset: 0, top: 45, bottom: 612 },
		roster: "cards"
	};
	var MYTHIC = {
		page: "look-mythic", canvas: true, channel: "my-channel", block: "lk-layer lk-slide", title: "my-title", info: "ll-my-info",
		status: "my-status", image: "my-map", help: "ll-my-help", hints: "my-hints", lines: [],
		row: "my-row", label: "my-label", value: "my-value", rows: [ 85, 111, 137, 163, 189, 220 ], colon: true,
		fly: ODST.fly, roster: "slots"
	};
	var LOOKS = {
		combined: Object.assign( {}, REACH, { roster: "nameplate" } ),
		reach: Object.assign( {}, REACH, { roster: "slim" } ),
		odst: ODST,
		mythic: MYTHIC
	};
	var look = LOOKS[ M.query( "cvar:lobby_style" ) ] || LOOKS.combined;

	var ROWS = [ [ "ruleset", "RULES" ], [ "map", "MAP" ], [ "limits", "LIMITS" ], [ "bots", "BOTS" ], [ "server", "SERVER" ], [ "start", "" ] ];
	var ROW_HELP = {
		ruleset: "Choose the rules the match is played with.",
		map: "Choose the map.",
		limits: "End the match on time or on frags.",
		bots: "Choose how many bots join the match.",
		server: "Choose where the match runs, how many can join, its name and its password."
	};
	var RULES_HELP = {
		DUEL: "One on one. The winner stays in and the next player steps up.",
		DEATHMATCH: "Everyone for themselves. The most frags wins.",
		TEAMDM: "Two teams. The team with the most frags wins.",
		DOMINATION: "Two teams fight to hold the control points.",
		FREEZETAG: "Two on two. A frozen player thaws when a teammate stays close.",
		ARCHSTILETTO: "One Archstiletto against everyone else."
	};
	var COLORS = [ "#c96a3a", "#3a7ac9", "#5aa04a", "#b5a03a", "#8a5ac0", "#3aa6a0", "#c04a72", "#8a93a1" ];
	var ICONS = "file://{images}/hub-icons/";

	var page = $( "#LobbyPage" ), stage = $( "#Stage" );
	page.AddClass( look.page );
	var root = look.canvas ? make( "Panel", stage, "lk-canvas" ) : stage;

	var s = M.s;
	var notice = "", noticeAt = 0;     // the last refusal, until something changes or 5 s pass

	var good = false;                  // the notice is news, not a refusal
	function say( why, news )
	{
		notice = why;
		good = !!news;
		noticeAt++;
		var mine = noticeAt;
		if ( why )
			$.Schedule( 5, function () { if ( mine === noticeAt ) { notice = ""; renderText(); } } );
		renderText();
		return !why;
	}
	function plural( n, word ) { return n + " " + word + ( n === 1 ? "" : "s" ); }
	function setText( el, text ) { if ( el.text !== text ) el.text = text; }

	// --- prompts: the pad in use, or the keyboard ---------------------------------------
	var pad = M.query( "cvar:in_lastdevice" ) === "1";
	var KEYS = { A: "enter", B: "esc", X: "x", Y: "y", START: "tab" };    // Xelu's, as in the hub menu
	K.skin.glyph = function ( key, file )
	{
		if ( !pad )
			return KEYS[ key ] ? { src: ICONS + "kb/" + KEYS[ key ] + ".png" } : null;
		return file ? { src: "file://{images}/glyphs/" + ( M.query( "cvar:in_padglyphs" ) || "xbox" ) + "/" + file + ".png" } : null;
	};
	function setDevice( on )
	{
		if ( on === pad )
			return;
		pad = on;
		renderHints();
		if ( entry ) entry.draw();
		if ( band ) band.draw();
		renderChat( true );
	}

	// --- the screen -----------------------------------------------------------------------
	var block = make( "Panel", root, look.block + " lk-out" );
	if ( look.channel )
		make( "Panel", block, look.channel );
	else
	{
		make( "Panel", block, "ll-panelbg" );
		make( "Panel", block, "ll-banner" );
		label( make( "Panel", block, "ll-banner-turn" ), "", "Pregame Lobby" );
	}
	var image = make( "Panel", block, "lk-ph ll-image " + look.image );
	label( image, "lk-ph-text", "NO PREVIEW" );
	var imageArt = make( "Panel", image, "ll-image-art" );
	var titleEl = label( block, look.title, "" );
	var infoEl = make( "Button", block, "ll-info " + look.info, { hit: true } );
	label( infoEl, "", "" );
	infoEl.SetPanelEvent( "onactivate", copyCode );
	var statusEl = label( block, "ll-status lk-wrap " + look.status, "" );
	var countEl = look.count ? label( block, look.count, "" ) : null;
	look.lines.forEach( function ( y ) { make( "Panel", block, look.canvas ? "od-line" : "rc-rule", { y: y } ); } );
	var rowsEl = make( "Panel", block, "ll-layer" );
	var helpEl = label( block, "lk-wrap " + look.help, "" );
	if ( !look.channel )
		make( "Panel", root, "ll-keystripe" );
	var hintsEl = make( "Panel", root, "lk-hints " + look.hints );
	var rosterEl = make( "Panel", root, "ll-roster lk-fade lk-out" );
	var details = look.slides ? make( "Panel", root, "rc-details" ) : null;
	var chatEl = make( "Panel", root, "ll-chat lk-fade lk-out" );
	make( "Panel", root, "ll-flytint" );
	var flyLayer = make( "Panel", root, "ll-layer" );

	var list = K.List( { rows: ROWS.map( function ( r, i )
		{
			var row = make( "Button", rowsEl, look.row, { y: look.rows[ i ], hit: true } );
			label( row, r[ 0 ] === "start" ? "lk-hidden" : look.label, r[ 1 ] + ( look.colon ? ":" : "" ) );
			label( row, r[ 0 ] === "start" ? "" : look.value, "" );
			return row;
		} ),
		focus: ROWS.length - 1, click: true,
		disabled: function ( i ) { return !rowEnabled( ROWS[ i ][ 0 ] ); },
		onFocus: function ( i ) { moved( "list", i ); renderText(); },
		onConfirm: function ( i ) { openRow( ROWS[ i ][ 0 ] ); } } );

	// a focus sound when the focus really moved
	var at = {};
	function moved( what, i )
	{
		if ( at[ what ] !== undefined && at[ what ] !== i )
			M.sound( "move" );
		at[ what ] = i;
	}

	function rowEnabled( id )
	{
		if ( id === "start" )
			return s.host ? s.canCancel || s.canStart : s.canReady;
		return s.canEdit && ( s.server || id !== "server" && id !== "bots" );
	}

	function limitsText()
	{
		var out = [];
		if ( s.minutes ) out.push( s.minutes + " MIN" );
		if ( s.frags ) out.push( plural( s.frags, "FRAG" ) );
		return out.join( " / " ) || "NONE";
	}
	function botsText()
	{
		var b = s.server ? s.server.bots : "";
		return b === "" ? "SET BY RULES" : b === "fill" ? "FILL" : b === "0" ? "NONE" : b;
	}
	function rowText( id )
	{
		switch ( id )
		{
			case "ruleset": return s.rulesetName.toUpperCase();
			case "map": return s.mapName.toUpperCase();
			case "limits": return limitsText();
			case "bots": return botsText();
			case "server": return s.server ? ( s.server.dedicated ? "DEDICATED" : "THIS PC" ) + " / " + s.server.max : "THIS PC";
			case "start":
				if ( !s.host )
					return s.me && s.me.ready ? "NOT READY" : "READY";
				return s.canCancel ? "CANCEL START" : "START GAME";
		}
		return "";
	}

	function infoText()
	{
		if ( !s.active )
			return "";
		var t = s.network === "online" ? ( s.room ? "Room code " + s.room : "Online lobby" )
			: s.network === "lan" ? "This lobby is on the local network." : "This lobby is offline.";
		if ( s.locked ) t += s.network === "online" ? " - password needed" : " It needs a password.";
		return t;
	}
	function statusText()
	{
		if ( s.error || M.offline )
			return s.error || "The lobby isn't answering.";
		if ( notice )
			return notice;
		if ( s.phase === "COUNTDOWN" )
			return countEl ? "The game starts in" : "The game starts in " + plural( s.left, "second" ) + ".";
		if ( s.phase !== "WAITING" )
			return s.status;
		if ( s.warning )
			return s.warning;
		var ready = s.players.filter( function ( p ) { return p.ready; } ).length;
		if ( ready )
			return ready + " of " + plural( s.players.length, "player" ) + ( s.players.length === 1 ? " is ready." : " ready." );
		return s.host ? "Ready to start." : ( s.leader ? s.leader.name : "The host" ) + " is the party leader.";
	}

	function renderText()
	{
		var id = ROWS[ list.focus ][ 0 ];
		setText( statusEl, statusText() );
		statusEl.SetHasClass( "bad", !!( s.error || M.offline || notice && !good ) );
		if ( countEl )
			setText( countEl, s.phase === "COUNTDOWN" ? String( s.left ) : "" );
		setText( helpEl, id !== "start" ? ( s.host ? ROW_HELP[ id ] : "Only the party leader can change this." )
			: s.host ? "Start now, or press Ready: the match starts by itself once everyone is ready."
			: "The match starts once everyone is ready." );
	}

	function renderHints()
	{
		var h = [ [ "A", "Select", "accept" ] ];
		if ( s.phase === "COUNTDOWN" )
			h.push( [ "X", s.host ? "Cancel" : "Not ready", "x" ] );
		else if ( s.canReady )
			h.push( [ "X", s.me && s.me.ready ? "Not ready" : "Ready", "x" ] );
		if ( s.canChat )
			h.push( [ "Y", "Chat", "y" ] );
		h.push( [ "START", "Menu", "start" ] );
		h.push( [ "B", rosterOn ? "Back" : "Leave", "back" ] );
		K.hints( hintsEl, h );
	}

	// --- the party --------------------------------------------------------------------------
	var roster = null, rosterOn = false, rosterKey = "", rosterCols = 1, rosterTop = 0, party = [];

	function icon( parent, cls, name )
	{
		return make( "Image", parent, "ll-icon " + cls, { src: ICONS + name + ".svg" } );
	}
	function color( p ) { return COLORS[ p.seat % COLORS.length ]; }
	function role( p )
	{
		return p.connected === false ? "CONNECTING" : ( p.host ? "LEADER  -  " : "" ) + ( p.ready ? "READY" : "NOT READY" );
	}

	// ODST's nameplate with what the lobby knows about a player
	function card( parent, p, x, y )
	{
		var c = make( "Button", parent, "od-card" + ( p ? p.ready ? " talking" : "" : " od-card-empty" ), { x: x, y: y, hit: true } );
		make( "Panel", c, "od-card-bg" );
		if ( !p )
		{
			label( c, "ll-card-open", "Open" );
			return c;
		}
		var box = make( "Panel", c, "od-card-model ll-card-model", { style: "background-color:" + color( p ) + "55;" } );
		icon( box, "ll-card-user", "user" );
		make( "Panel", c, "od-card-fill" );
		label( c, "od-card-name", p.name );
		make( "Panel", c, "od-card-bar", { style: "background-color:" + color( p ) + ";" } );
		label( c, "ll-card-role", role( p ) );
		if ( p.host )
			icon( c, "ll-card-crown", "crown" );
		if ( p.ready )
			icon( c, "ll-card-check", "check" );
		return c;
	}

	// the player list (sokky's "playerList" design): a header, one big plate for the
	// local player, a coloured plate each for the rest
	var ART = "file://{images}/lobby/";
	function mark( parent, cls, file ) { return make( "Image", parent, cls, { src: ART + file + ".svg" } ); }
	function number( p ) { return ( p.seat < 9 ? "0" : "" ) + ( p.seat + 1 ); }

	function bigPlate( parent, p, y )
	{
		var c = make( "Button", parent, "pl-big", { x: 4, y: y, hit: true } );
		var side = make( "Panel", c, "pl-side" );
		if ( p.host ) mark( side, "pl-crown", "crown" );
		mark( side, "pl-one", "player1" );
		var pic = make( "Panel", c, "pl-pic" );
		if ( p.ready ) icon( pic, "pl-check", "check" );
		var strip = make( "Panel", c, "pl-strip" );
		label( strip, "pl-number", number( p ) );
		label( strip, "pl-name", p.name );
		make( "Panel", c, "pl-stripes" );
		make( "Panel", c, "pl-focus" );
		return c;
	}
	function plate( parent, p, y )
	{
		var c = make( "Button", parent, "pl-row pl-c" + p.seat % 8, { y: y, hit: true } );
		var pic = make( "Panel", c, "pl-pic" );
		if ( p.ready ) icon( pic, "pl-check", "check" );
		label( c, "pl-number", number( p ) );
		label( c, "pl-name", p.name );
		make( "Panel", c, "pl-focus" );
		return c;
	}
	// a crowd: two columns of sixteen
	function miniPlate( parent, p, i )
	{
		var c = make( "Button", parent, "pl-mini" + ( p.host ? " host" : "" ), { x: 141 * ( i % 2 ), y: 30 * Math.floor( i / 2 ), hit: true } );
		var pic = make( "Panel", c, "pl-pic" );
		if ( p.ready ) icon( pic, "pl-check", "check" );
		if ( p.host ) mark( c, "pl-crown", "crown" );
		label( c, "pl-name", p.name );
		make( "Panel", c, "pl-focus" );
		return c;
	}
	function playerList( kind, max )
	{
		var n = party.length, rows = [], i;
		var head = make( "Panel", make( "Panel", rosterEl, "pl-head" ), "pl-count" );
		label( head, "", String( n ) );
		label( head, "pl-max", "/ " + max );
		var crowd = n > ( kind === "nameplate" ? 8 : 7 );
		// the local player stands above the list: on the big plate, or on a plain one over a crowd
		var first = s.me && ( crowd || kind === "nameplate" ) ? 1 : 0;
		rosterCols = crowd ? 2 : 1;
		rosterTop = first;
		if ( crowd )
		{
			// you, the leader, everyone else
			var rank = function ( p ) { return p === s.me ? 0 : p.host ? 1 : 2; };
			party.sort( function ( a, b ) { return rank( a ) - rank( b ); } );
			if ( first )
				rows.push( plate( make( "Panel", rosterEl, "pl-solo" ), party[ 0 ], 0 ) );
		}
		else if ( first )
			rows.push( bigPlate( rosterEl, party[ 0 ], 66 ) );
		var top = !first ? 66 : crowd ? 118 : 197;
		var box = make( "Panel", rosterEl, "pl-list" + ( crowd ? " crowd" : "" ), { y: top } );
		make( "Panel", box, "pl-hatch" );
		// a crown's tab stands left of the leader's plate, as it does on the big one;
		// the small plates of a crowd carry the crown inside
		for ( i = 0; i < n; i++ )
			if ( party[ i ].host && ( crowd ? first && !i : i >= first ) )
				mark( make( "Panel", rosterEl, "pl-side pl-tab", { y: crowd ? 66 : top + 3 + 47 * ( i - first ) } ), "pl-crown", "crown" );
		for ( i = first; i < n; i++ )
			rows.push( crowd ? miniPlate( box, party[ i ], i - first ) : plate( box, party[ i ], 47 * ( i - first ) ) );
		return rows;
	}

	function buildRoster()
	{
		var kind = look.roster;
		var max = Math.max( s.max, s.players.length );
		party = s.players.slice();
		// ODST's four cards only hold four; a bigger party gets the player list
		if ( kind === "cards" && max > 4 )
			kind = "nameplate";
		if ( kind === "nameplate" && s.me )
			party = [ s.me ].concat( party.filter( function ( p ) { return p !== s.me; } ) );
		var key = JSON.stringify( [ party, max, s.active ] );
		if ( key === rosterKey )
			return;
		rosterKey = key;
		var keep = roster ? roster.focus : 0, rows = [], i, n = party.length;
		rosterEl.RemoveAndDeleteChildren();
		page.SetHasClass( "wide-roster", kind === "cards" );
		if ( !s.active )
		{
			roster = K.List( { rows: [] } );
			return;
		}
		if ( kind === "cards" || kind === "slots" )
			label( rosterEl, kind === "cards" ? "od-count" : "my-count", plural( n, "Player" ) + " (" + max + " max)" );
		rosterCols = 1;
		if ( kind === "cards" )
			for ( i = 0; i < max; i++ )
				rows.push( card( rosterEl, party[ i ], 803, 82 + 132 * i ) );
		else if ( kind === "slots" )
		{
			for ( i = 0; i < n; i++ )
			{
				var p = party[ i ], slot = make( "Button", rosterEl, "my-slot", { y: 64 + 32 * i, hit: true } );
				make( "Panel", slot, "my-slot-team", { style: "background-color:" + color( p ) + ";" } );
				label( slot, "my-slot-name", p.name );
				label( slot, "my-slot-tag", role( p ) );
				if ( p.host ) icon( slot, "ll-my-crown", "crown" );
				if ( p.ready ) icon( slot, "ll-my-check", "check" );
				rows.push( slot );
			}
			make( "Panel", rosterEl, "my-party-bar", { y: 64, h: 32 * n - 2 } );
			if ( n < max )
			{
				make( "Panel", rosterEl, "my-looking-ring", { y: 69 + 32 * n } );
				label( rosterEl, "my-looking", "Looking for player...", { y: 70 + 32 * n } );
			}
		}
		else
			rows = playerList( kind, max );
		roster = K.List( { rows: rows, focus: Math.min( keep, rows.length - 1 ), wraps: false, click: true,
			onFocus: function ( i ) { if ( rosterOn ) moved( "roster", i ); showDetails( i ); },
			onConfirm: pickPlayer } );
		// from the list, a click on the party moves the focus over first
		rows.forEach( function ( row, i )
		{
			row.SetPanelEvent( "onactivate", function ()
			{
				var was = rosterOn;
				setRoster( true );
				roster.set( i );
				if ( was || party[ i ] === s.me )
					roster.confirm();
			} );
		} );
		roster.setActive( rosterOn );
	}

	// up, down, left and right in the player list; false when there is nothing that way
	function moveRoster( a )
	{
		var i = roster.focus, g = i - rosterTop;
		if ( rosterCols < 2 )
			return a === "up" || a === "down" ? ( roster.move( a === "up" ? -1 : 1 ), true ) : false;
		if ( g < 0 )
			return a === "down" ? ( roster.move( 1 ), true ) : a === "up";
		if ( a === "up" ) roster.set( g < 2 ? ( rosterTop ? 0 : i ) : i - 2 );
		else if ( a === "down" ) roster.move( 2 );
		else if ( a === "right" && g % 2 === 0 ) roster.move( 1 );
		else if ( a === "left" && g % 2 ) roster.move( -1 );
		else return false;
		return true;
	}

	function pickPlayer( i )
	{
		var p = party[ i ];
		if ( p && p === s.me )
			toggleReady();
		else if ( !p && s.room )
			copyCode();
	}

	function setRoster( on )
	{
		if ( on === rosterOn || on && ( !roster.rows.length ) )
			return;
		rosterOn = on;
		at.roster = undefined;
		page.SetHasClass( "roster-focus", on );
		if ( look.slides )
		{
			block.SetHasClass( "lk-out", on );
			K.input.lock( on ? 300 : 200 );
		}
		list.setActive( !on );
		roster.setActive( on );
		M.sound( on ? "move" : "back" );
		renderHints();
	}

	function showDetails( i )
	{
		if ( !details )
			return;
		details.RemoveAndDeleteChildren();
		var p = party[ i ];
		label( details, "rc-d-name", p ? p.name.toUpperCase() : "OPEN SEAT" );
		if ( !p )
		{
			label( details, "rc-d-sub lk-wrap", s.network === "online" && s.room ? "Friends join with room code " + s.room + ". Select this seat to copy it."
				: s.network === "lan" ? "Players on this network can join." : "This lobby is offline, so nobody can join it.", { w: 420 } );
			return;
		}
		label( details, "rc-d-sub", ( p.host ? "PARTY LEADER" : "PARTY MEMBER" ) + ( p === s.me ? "  -  YOU" : "" ) );
		[ [ "Status", p.connected === false ? "Connecting" : p.ready ? "Ready" : "Not ready" ], [ "Seat", ( p.seat + 1 ) + " of " + s.max ] ]
			.forEach( function ( kv, k )
			{
				label( details, "rc-d-key", kv[ 0 ], { y: 108 + 48 * k } );
				label( details, "rc-d-val", kv[ 1 ], { y: 126 + 48 * k } );
			} );
		if ( p === s.me && s.canReady )
			label( details, "rc-d-sub", p.ready ? "Select your name to take back your ready." : "Select your name to ready up.", { y: 210 } );
	}

	// --- flyouts -------------------------------------------------------------------------------
	// make() of a flyout returns { title, items: [ { text, help, chosen, locked,
	// image, pick(), col: [ { text, chosen, locked, pick() } ] } ] }. It runs again
	// whenever the lobby changes, so an open flyout always shows the real state.
	// An item with a col opens it on the right; pick() returns true to close.

	var fly = null;

	function openFly( id, y, build )
	{
		closeFly();
		var f = fly = { id: id, y: y + look.fly.inset, build: build, inCol: false, focus: -1, colFocus: 0 };
		f.catcher = make( "Button", flyLayer, "ll-catcher", { hit: true } );
		f.catcher.SetPanelEvent( "onactivate", function () { M.sound( "back" ); closeFly(); } );
		f.el = make( "Panel", flyLayer, "od-fly ll-layer lk-out" );
		f.layer = { modal: true, id: id, on: flyKey };
		at.fly = at.col = undefined;
		page.AddClass( "flyout-open" );
		list.rows[ list.focus ].AddClass( "ll-source" );
		K.input.push( f.layer );
		drawFly();
		$.Schedule( 0, function () { if ( f.el.IsValid() ) f.el.RemoveClass( "lk-out" ); } );
	}

	function closeFly()
	{
		if ( !fly )
			return;
		var f = fly;
		fly = null;
		K.input.pop( f.layer );
		page.RemoveClass( "flyout-open" );
		list.rows.forEach( function ( r ) { r.RemoveClass( "ll-source" ); } );
		f.catcher.DeleteAsync( 0 );
		f.el.AddClass( "lk-out" );
		f.el.DeleteAsync( 0.16 );
	}

	function drawFly()
	{
		var f = fly, g = look.fly, m = f.model = f.build(), n = m.items.length, i;
		if ( f.focus < 0 )
			for ( f.focus = 0, i = 0; i < n; i++ )
				if ( m.items[ i ].chosen )
					f.focus = i;
		f.focus = Math.min( f.focus, n - 1 );
		// tall enough for the longest list, and starting at its row unless that runs off the screen
		var twoLevel = m.items.some( function ( it ) { return it.col || it.enter; } );
		var h = Math.max( n * g.step + ( twoLevel ? 74 : 0 ), 150 );
		m.items.forEach( function ( it ) { if ( it.col ) h = Math.max( h, it.col.length * g.step ); } );
		// up by whole rows, so that one of them still lines up with the tab
		var top = f.y;
		while ( top + h > g.bottom && top - g.step >= g.top )
			top -= g.step;
		f.top = top;
		f.el.RemoveAndDeleteChildren();
		make( "Panel", f.el, "od-darkcol ll-darkcol", { x: g.col, y: top, w: g.end - g.col, h: h } );
		make( "Panel", f.el, "od-grey", { x: g.list, y: top, w: g.col - g.list, h: h } );
		make( "Panel", f.el, "od-grey", { x: g.tab, y: f.y, w: g.list - g.tab, h: g.step } );
		label( f.el, "od-tab-title", m.title, { x: g.tab + 10, y: f.y + ( g.inset ? 5 : 4 ) } );
		make( "Panel", f.el, "od-fly-line", { x: g.list, y: top + n * g.step, w: g.col - g.list } );
		if ( n * g.step + 1 < h )
			make( "Panel", f.el, "od-fly-fade", { x: g.list, y: top + n * g.step + 1, w: g.col - g.list, h: h - n * g.step - 1 } );
		f.note = twoLevel ? label( f.el, "od-help od-help-dark lk-wrap", "", { x: g.list + 18, y: top + n * g.step + 8, w: g.col - g.list - 30 } ) : null;
		f.right = make( "Panel", f.el, "ll-layer" );
		f.list = K.List( { rows: m.items.map( function ( it, k ) { return option( f.el, it, g.list, top + g.step * k, g.col - g.list ); } ),
			focus: f.focus, click: true,
			disabled: function ( k ) { return !!m.items[ k ].locked; },
			onFocus: function ( k ) { moved( "fly", k ); f.focus = k; drawColumn(); },
			onConfirm: function ( k )
			{
				var it = m.items[ k ];
				if ( it.col )
					enterColumn();
				else
					picked( it );
			} } );
		// over in the column, the list still answers the mouse
		f.list.rows.forEach( function ( row, k )
		{
			row.SetPanelEvent( "onmouseover", function ()
			{
				if ( !K.mouseMoved() || f.focus === k && !f.inCol )
					return;
				leaveColumn();
				f.list.set( k );
			} );
			row.SetPanelEvent( "onactivate", function () { leaveColumn(); f.list.set( k ); f.list.confirm(); } );
		} );
		f.list.setActive( !f.inCol );
	}

	function option( parent, it, x, y, w )
	{
		var r = make( "Button", parent, "od-opt ll-opt" + ( it.chosen ? " chosen" : "" ) + ( it.locked ? " locked" : "" ),
			{ x: x, y: y, w: w, h: look.fly.step, hit: true } );
		label( r, "", it.text );
		if ( it.value )
			label( r, "ll-opt-value", it.value );
		return r;
	}

	function drawColumn()
	{
		var f = fly, g = look.fly, it = f.model.items[ f.focus ], w = g.end - g.col;
		f.right.RemoveAndDeleteChildren();
		f.col = null;
		if ( f.note )
			setText( f.note, it.help || "" );
		if ( it.col )
		{
			if ( !f.inCol )
				for ( var i = 0; i < it.col.length; i++ )
					if ( it.col[ i ].chosen )
						f.colFocus = i;
			f.colFocus = Math.min( f.colFocus, it.col.length - 1 );
			make( "Panel", f.right, "od-grey", { x: g.col, y: f.top, w: w, h: it.col.length * g.step } );
			f.col = K.List( { rows: it.col.map( function ( c, k ) { return option( f.right, c, g.col, f.top + g.step * k, w ); } ), focus: f.colFocus,
				disabled: function ( k ) { return !!it.col[ k ].locked; },
				onFocus: function ( k ) { if ( f.inCol ) moved( "col", k ); f.colFocus = k; },
				onConfirm: function ( k ) { picked( it.col[ k ] ); } } );
			f.col.rows.forEach( function ( row, k )
			{
				row.SetPanelEvent( "onmouseover", function () { if ( K.mouseMoved() && ( !f.inCol || f.colFocus !== k ) ) { enterColumn(); f.col.set( k ); } } );
				row.SetPanelEvent( "onactivate", function () { enterColumn(); f.col.set( k ); f.col.confirm(); } );
			} );
			f.col.setActive( f.inCol );
			if ( f.inCol )
				f.list.rows[ f.focus ].AddClass( "focused" );
			return;
		}
		f.inCol = false;
		var y = f.top + 10;
		if ( it.image )
		{
			var box = make( "Panel", f.right, "lk-ph ll-image", { x: g.col + 11, y: y, w: w - 22, h: 88 } );
			label( box, "lk-ph-text", "NO PREVIEW" );
			mapArt( make( "Panel", box, "ll-image-art" ), it.image );
			y += 96;
		}
		if ( !f.note && it.help )
			label( f.right, "od-help lk-wrap", it.help, { x: g.col + 19, y: y, w: w - 34 } );
	}

	function enterColumn()
	{
		var f = fly;
		if ( !f || !f.col || f.inCol )
			return;
		f.inCol = true;
		at.col = undefined;
		f.list.setActive( false );
		f.list.rows[ f.focus ].AddClass( "focused" );
		f.col.setActive( true );
	}
	function leaveColumn()
	{
		var f = fly;
		if ( !f || !f.inCol )
			return;
		f.inCol = false;
		f.col.setActive( false );
		f.list.setActive( true );
	}

	function picked( it )
	{
		M.sound( "accept" );
		if ( it.pick && it.pick() )
			closeFly();
		else
			leaveColumn();
	}

	function flyKey( a )
	{
		var f = fly, l = f.inCol ? f.col : f.list;
		switch ( a )
		{
			case "up": l.move( -1 ); break;
			case "down": l.move( 1 ); break;
			case "accept": l.confirm(); break;
			case "right": if ( f.col && !f.inCol ) { M.sound( "move" ); enterColumn(); } break;
			case "left": if ( f.inCol ) { M.sound( "back" ); leaveColumn(); } break;
			case "back": M.sound( "back" ); if ( f.inCol ) leaveColumn(); else closeFly(); break;
		}
		return true;
	}

	// a map's picture is the game's own (Stiletto ships them with its lobby page)
	function mapArt( el, id )
	{
		el.style.backgroundImage = 'url("file://{game}/data/web/lobby-menu/thumbnails/' + id + '.png")';
	}

	// --- what each row opens -------------------------------------------------------------------
	function flyRuleset()
	{
		return { title: "RULES", items: s.rulesets.map( function ( r )
		{
			return { text: r.name, chosen: r.id === s.ruleset, locked: r.available === false,
				help: r.available === false ? "These rules aren't in this build." : RULES_HELP[ r.id ] || r.name,
				pick: function () { return say( M.setRuleset( r.id ) ); } };
		} ) };
	}
	function flyMap()
	{
		return { title: "MAP", items: s.maps.map( function ( m )
		{
			return { text: m.name, chosen: m.id === s.map, image: m.id, help: m.name,
				pick: function () { return say( M.setMap( m.id ) ); } };
		} ) };
	}

	// a column of numbers around the current one, and one to type
	function numbers( presets, now, none, name, max, set )
	{
		var all = presets.slice();
		if ( now && all.indexOf( now ) < 0 )
			all.push( now );
		all.sort( function ( a, b ) { return a - b; } );
		return all.map( function ( n )
		{
			return { text: n ? String( n ) : none, chosen: n === now, pick: function () { say( set( n ) ); } };
		} ).concat( [ { text: "Other...", pick: function ()
		{
			ask( { title: name, body: "0 to " + max + ". 0 turns it off.", text: String( now ), max: 3, digits: true, done: function ( t )
			{
				var n = Number( t );
				return /^\d+$/.test( t ) && n <= max ? set( n ) : "Enter a number from 0 to " + max + ".";
			} } );
		} } ] );
	}
	function flyLimits()
	{
		return { title: "LIMITS", items: [
			{ text: "Time", value: s.minutes ? s.minutes + " min" : "None", help: "The match ends after this many minutes.",
				col: numbers( [ 0, 3, 5, 10, 15, 20, 30 ], s.minutes, "No limit", "TIME LIMIT", 180, function ( n ) { return M.setLimits( n, s.frags ); } ) },
			{ text: "Frags", value: s.frags ? String( s.frags ) : "None", help: "The match ends when someone reaches this score.",
				col: numbers( [ 0, 5, 10, 15, 20, 30, 50 ], s.frags, "No limit", "FRAG LIMIT", 999, function ( n ) { return M.setLimits( s.minutes, n ); } ) } ] };
	}

	function flyBots()
	{
		var now = s.server.bots, free = M.freeSeats();
		function bots( v, text, help )
		{
			return { text: text, help: help, chosen: now === v, pick: function () { return say( M.setServer( { bots: v } ) ); } };
		}
		var items = [
			bots( "", "Set by rules", s.seatbots ? s.rulesetName + " fills its own empty places with bots." : "Leave it to the rules and the map." ),
			bots( "0", "None", "Players only." ) ];
		// rules that seat their own bots only know on and off
		if ( s.seatbots )
			items.push( bots( "fill", "On", s.rulesetName + " fills its own empty places with bots." ) );
		else
		{
			for ( var i = 1; i <= Math.min( free, 8 ); i++ )
				items.push( bots( String( i ), plural( i, "bot" ), plural( i, "bot" ) + " in the match. A player who joins later takes a bot's place." ) );
			items.push( bots( "fill", "Fill empty seats", "Bots take every free seat: " + free + " now." ) );
		}
		if ( !items.some( function ( it ) { return it.chosen; } ) )
			items.splice( items.length - 1, 0, bots( now, s.seatbots ? "On" : plural( Number( now ), "bot" ), "The number of bots now." ) );
		if ( s.seatbots && items.length > 3 )
			items.pop();
		return { title: "BOTS", items: items };
	}

	function flyServer()
	{
		var v = s.server;
		function choice( key, value, text, locked )
		{
			return { text: text, chosen: v[ key ] === value, locked: locked, pick: function () { var c = {}; c[ key ] = value; say( M.setServer( c ) ); } };
		}
		var seats = [ 2, 3, 4, 6, 8, 10, 12, 16 ].filter( function ( n ) { return n <= v.seats; } );
		if ( seats.indexOf( v.max ) < 0 )
			seats.push( v.max );
		seats = seats.sort( function ( a, b ) { return a - b; } ).map( function ( n ) { return choice( "max", n, String( n ), n < s.players.length ); } );
		seats.push( { text: "Other...", pick: function ()
			{ ask( { title: "SEATS", body: "1 to " + v.seats + ".", text: String( v.max ), max: 2, digits: true, done: function ( t )
				{ return /^\d+$/.test( t ) ? M.setServer( { max: Number( t ) } ) : "Enter a number from 1 to " + v.seats + "."; } } ); } } );
		return { title: "SERVER", items: [
			{ text: "Runs on", value: v.dedicated ? "Dedicated" : "This PC",
				help: v.dedicated ? "A separate server on this PC. It keeps running after you leave." : "Your game hosts the match. It ends when you leave.",
				col: [ choice( "dedicated", false, "This PC" ), choice( "dedicated", true, "Dedicated server", !v.canDedicated ) ] },
			{ text: "Seats", value: String( v.max ), help: "How many players can join.", col: seats },
			{ text: "Public", value: v.listed ? "On" : "Off", help: "Show the match in the public server list.",
				col: [ choice( "listed", false, "Off" ), choice( "listed", true, "On" ) ] },
			{ text: "Name", value: v.name ? short( v.name ) : "", enter: true, help: v.name || "Named after you.", pick: function ()
				{ ask( { title: "SERVER NAME", body: "Leave it empty to name it after you.", text: v.name, max: 63, done: function ( t ) { return M.setServer( { name: t.trim() } ); } } ); } },
			{ text: "Password", value: v.password ? "Set" : "None", enter: true, help: v.password ? "Password: " + v.password : "Anyone who finds the lobby can join.", pick: function ()
				{ ask( { title: "PASSWORD", body: "Leave it empty for no password.", text: v.password, max: 63, done: function ( t ) { return M.setServer( { password: t } ); } } ); } }
		] };
	}
	function short( t ) { return t.length > 14 ? t.slice( 0, 13 ) + "..." : t; }

	function flyMenu()
	{
		var items = [];
		if ( s.room )
			items.push( { text: "Copy room code", help: "Room code " + s.room + ". Friends join with it.", pick: function () { copyCode(); return true; } } );
		items.push( { text: "Leave lobby", help: s.host ? "Closes the lobby for everyone." : "Goes back to the title menu.", pick: function () { closeFly(); askLeave(); return false; } } );
		return { title: "MENU", items: items };
	}

	function openRow( id )
	{
		M.sound( "accept" );
		var y = look.rows[ list.focus ];
		switch ( id )
		{
			case "ruleset": return openFly( id, y, flyRuleset );
			case "map": return openFly( id, y, flyMap );
			case "limits": return openFly( id, y, flyLimits );
			case "bots": return openFly( id, y, flyBots );
			case "server": return openFly( id, y, flyServer );
			case "start":
				if ( !s.host )
					return toggleReady();
				say( s.canCancel ? M.cancel() : M.begin() );
		}
	}

	function toggleReady()
	{
		if ( s.phase === "COUNTDOWN" && s.host )
			return say( M.cancel() );
		if ( s.canReady )
			say( M.ready( !( s.me && s.me.ready ) ) );
	}

	function copyCode()
	{
		if ( !s.room )
			return;
		M.sound( "accept" );
		var why = M.copyCode();
		say( why || "Room code copied.", !why );
	}

	// what is under a question or a line being typed doesn't take clicks
	function scrim() { return make( "Button", stage, "ll-scrim", { hit: true } ); }

	// --- bands: a question, or a wait ---------------------------------------------------------
	var band = null;

	function openBand( o )
	{
		closeBand();
		var b = band = { id: o.id };
		b.scrim = scrim();
		b.el = make( "Button", stage, "lk-band ll-band lk-out", { hit: true } );
		b.layer = { modal: true, id: o.id, on: function ( a )
		{
			if ( a === "accept" && o.yes ) { M.sound( "accept" ); closeBand(); o.yes(); }
			else if ( a === "back" ) { M.sound( "back" ); if ( o.no ) o.no(); else closeBand(); }
			return true;
		} };
		b.draw = function ()
		{
			b.el.RemoveAndDeleteChildren();
			label( b.el, "lk-band-title", o.title );
			label( b.el, "lk-band-body lk-wrap", o.body );
			K.hints( make( "Panel", b.el, "lk-hints lk-band-hints" ), o.keys );
		};
		b.draw();
		K.input.push( b.layer );
		$.Schedule( 0, function () { if ( b.el.IsValid() ) b.el.RemoveClass( "lk-out" ); } );
	}
	function closeBand()
	{
		if ( !band )
			return;
		K.input.pop( band.layer );
		band.scrim.DeleteAsync( 0 );
		band.el.AddClass( "lk-out" );
		band.el.DeleteAsync( 0.25 );
		band = null;
	}

	function leave() { say( M.leave() ); }
	function askLeave()
	{
		openBand( { id: "leave", title: "LEAVE LOBBY?", body: s.host ? "Leaving closes the lobby for everyone." : "You go back to the title menu.",
			keys: [ [ "A", "Leave", "accept" ], [ "B", "Stay", "back" ] ], yes: leave } );
	}

	// --- typing: a line of text, with a keyboard on screen for pads -----------------------------
	var KEYROWS = [ "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._@" ];
	var entry = null;

	function ask( o )
	{
		closeEntry();
		var e = entry = { o: o, shift: false, r: 1, c: 0 };
		e.scrim = scrim();
		e.el = make( "Button", stage, "ll-entry", { hit: true } );
		label( e.el, "ll-entry-title", o.title );
		e.body = label( e.el, "ll-entry-body lk-wrap", o.body );
		e.text = $.CreatePanel( "TextEntry", e.el, "EntryText", { "class": "ll-text ll-entry-text" + ( o.mask ? " masked" : "" ), maxchars: String( o.max ) } );
		e.text.text = o.text || "";
		e.stars = o.mask ? label( e.el, "ll-entry-stars", "" ) : null;
		e.text.SetPanelEvent( "ontextentrychange", function () { if ( e.stars ) setText( e.stars, new Array( e.text.text.length + 1 ).join( "*" ) ); } );
		e.text.SetPanelEvent( "oninputsubmit", submitEntry );
		e.keys = make( "Panel", e.el, "ll-keys" );
		e.hints = make( "Panel", e.el, "lk-hints ll-entry-hints" );
		// typing is read in filter.on; the layer keeps clicks on the hints working
		e.layer = { modal: true, id: "entry", on: function ( a )
		{
			if ( a === "accept" ) submitEntry();
			else if ( a === "back" ) cancelEntry();
			return true;
		} };
		e.draw = function ()
		{
			K.hints( e.hints, pad ? [ [ "A", "Type" ], [ "X", "Delete" ], [ "Y", "Space" ], [ "LB", "Shift" ], [ "START", "Done", "accept" ], [ "B", "Cancel", "back" ] ]
				: [ [ "A", "Done", "accept" ], [ "B", o.cancel ? "Leave" : "Cancel", "back" ] ] );
			e.el.SetHasClass( "with-keys", pad );
			e.keys.RemoveAndDeleteChildren();
			if ( !pad )
				return;
			keyRows().forEach( function ( r, y ) { r.forEach( function ( k, x )
			{
				var b = make( "Button", e.keys, "ll-key" + ( y === e.r && x === e.c ? " focused" : "" ), { x: 44 * x, y: 32 * y, w: 40, h: 28, hit: true } );
				label( b, "", e.shift ? k.toUpperCase() : k );
				b.SetPanelEvent( "onactivate", function () { e.r = y; e.c = x; type( k ); } );
			} ); } );
		};
		e.draw();
		K.input.push( e.layer );
		var focus = function () { if ( pad ) $.GetContextPanel().SetFocus(); else e.text.SetFocus(); };
		// a click beside the line would leave typing going nowhere
		e.scrim.SetPanelEvent( "onactivate", focus );
		e.el.SetPanelEvent( "onactivate", focus );
		focus();
	}
	function keyRows() { return ( entry.o.digits ? KEYROWS.slice( 0, 1 ) : KEYROWS ).map( function ( r ) { return r.split( "" ); } ); }
	function type( k )
	{
		var e = entry;
		if ( k === null ) e.text.text = e.text.text.slice( 0, -1 );
		else if ( e.text.text.length < e.o.max ) e.text.text += e.shift ? k.toUpperCase() : k;
		if ( e.stars ) setText( e.stars, new Array( e.text.text.length + 1 ).join( "*" ) );
		e.draw();
	}
	function closeEntry()
	{
		if ( !entry )
			return;
		K.input.pop( entry.layer );
		entry.scrim.DeleteAsync( 0 );
		entry.el.visible = false;
		entry.el.DeleteAsync( 0 );
		entry = null;
		$.GetContextPanel().SetFocus();
	}
	function submitEntry()
	{
		var e = entry;
		if ( !e )
			return;
		var why = e.o.done( e.text.text );
		if ( why )
		{
			e.body.text = why;
			e.body.AddClass( "bad" );
			return;
		}
		M.sound( "accept" );
		if ( entry === e )
			closeEntry();
		say( "" );
	}
	function cancelEntry()
	{
		var e = entry;
		M.sound( "back" );
		closeEntry();
		if ( e.o.cancel )
			e.o.cancel();
	}

	// pads work the keys on screen; the keyboard types into the line itself
	function entryKey( b, k )
	{
		var e = entry, rows = keyRows(), n = rows.length;
		if ( b.indexOf( "GP_" ) !== 0 )
		{
			if ( k === "Escape" ) cancelEntry();
			else e.text.SetFocus();
			return;
		}
		// A is Enter to a focused text line, which would send it half typed
		$.GetContextPanel().SetFocus();
		e.r = Math.min( e.r, n - 1 );
		switch ( b )
		{
			case "GP_DPAD_UP": e.r = ( e.r + n - 1 ) % n; break;
			case "GP_DPAD_DOWN": e.r = ( e.r + 1 ) % n; break;
			case "GP_DPAD_LEFT": e.c = ( e.c + 9 ) % 10; break;
			case "GP_DPAD_RIGHT": e.c = ( e.c + 1 ) % 10; break;
			case "GP_A": return type( rows[ e.r ][ e.c ] );
			case "GP_X": return type( null );
			case "GP_Y": return type( " " );
			case "GP_LSHOULDER": e.shift = !e.shift; break;
			case "GP_START": case "GP_MENU": return submitEntry();
			case "GP_B": return cancelEntry();
			default: return;
		}
		e.draw();
	}

	// --- chat ---------------------------------------------------------------------------------------
	var chatting = false, chatKey = "";
	var chatLines = make( "Panel", chatEl, "ll-chat-lines" );
	var chatText = $.CreatePanel( "TextEntry", chatEl, "ChatText", { "class": "ll-text ll-chat-text", maxchars: "240" } );
	var chatHint = make( "Panel", chatEl, "ll-chat-hint" );
	chatText.SetPanelEvent( "onfocus", function () { chatting = true; page.AddClass( "chatting" ); } );
	chatText.SetPanelEvent( "onblur", function () { chatting = false; page.RemoveClass( "chatting" ); renderChat( true ); } );
	chatText.SetPanelEvent( "oninputsubmit", function ()
	{
		var t = chatText.text.trim();
		if ( !t )
			return $.GetContextPanel().SetFocus();
		if ( say( M.say( t ) ) )
			chatText.text = "";
	} );

	function openChat()
	{
		if ( !s.canChat )
			return;
		if ( !pad )
			return chatText.SetFocus();
		ask( { title: "CHAT", body: "Say something to the party.", text: "", max: 200, done: function ( t ) { return t.trim() ? M.say( t.trim() ) : ""; } } );
	}

	function renderChat( force )
	{
		var key = JSON.stringify( [ s.chat, s.canChat, pad ] );
		if ( key === chatKey && !force )
			return;
		chatKey = key;
		chatLines.RemoveAndDeleteChildren();
		s.chat.forEach( function ( m )
		{
			// name and text are labels of their own: text is never read as markup
			var row = make( "Panel", chatLines, "ll-chat-row" );
			label( row, "ll-chat-name", ( m.name || "Player" ) + ":" );
			label( row, "ll-chat-line lk-wrap", String( m.text ) );
		} );
		chatEl.SetHasClass( "has-lines", s.chat.length > 0 );
		$.Schedule( 0, function () { chatLines.ScrollToBottom(); } );
		chatText.enabled = s.canChat;
		chatHint.RemoveAndDeleteChildren();
		chatHint.SetHasClass( "lk-hidden", !!chatText.text );
		K.glyph( chatHint, "Y" );
		label( chatHint, "lk-hint-text", "Chat" );
	}

	// --- keys ----------------------------------------------------------------------------------------
	K.input.filter.on = function ( e )
	{
		var b = String( e.bind || "" ).toUpperCase(), mouse = b.indexOf( "MOUSE" ) === 0 || b.indexOf( "MWHEEL" ) === 0;
		if ( b && !mouse )
			setDevice( b.indexOf( "GP_" ) === 0 );
		if ( entry )
		{
			if ( !mouse )
				entryKey( b, e.key );
			return true;
		}
		if ( chatting )
		{
			if ( e.key === "Escape" || b.indexOf( "GP_" ) === 0 )
				$.GetContextPanel().SetFocus();
			return true;
		}
		// the lists have their own focus: Enter and Tab must not work a panel's
		if ( !mouse )
			$.GetContextPanel().SetFocus();
		return false;
	};

	K.input.push( { id: "lobby", on: function ( a )
	{
		var l = rosterOn ? roster : list;
		if ( rosterOn && /^(up|down|left|right)$/.test( a ) && moveRoster( a ) )
			return true;
		switch ( a )
		{
			case "up": l.move( -1 ); break;
			case "down": l.move( 1 ); break;
			case "right": setRoster( true ); break;
			case "left": setRoster( false ); break;
			case "accept": l.confirm(); break;
			case "back": if ( rosterOn ) setRoster( false ); else { M.sound( "back" ); askLeave(); } break;
			case "x": if ( s.canReady || s.canCancel ) { M.sound( "accept" ); toggleReady(); } break;
			case "y": openChat(); break;
			case "start":
				setRoster( false );
				M.sound( "accept" );
				openFly( "menu", look.rows[ 0 ], flyMenu );
				break;
		}
		return true;
	} } );

	// --- the lobby changed ----------------------------------------------------------------------------
	var session = "", wasHost = null;

	M.onchange = function ()
	{
		var changed = JSON.stringify( [ s.map, s.ruleset, s.phase ] ) !== JSON.stringify( [ M.s.map, M.s.ruleset, M.s.phase ] );
		s = M.s;
		if ( changed )
			notice = "";
		if ( s.session !== session || s.host !== wasHost )
		{
			session = s.session;
			wasHost = s.host;
			at.list = undefined;
			list.set( ROWS.length - 1 );
		}
		titleEl.text = s.rulesetName ? s.rulesetName.toUpperCase() : "LOBBY";
		infoEl.GetChild( 0 ).text = infoText();
		if ( s.map )
			mapArt( imageArt, s.map );
		page.SetHasClass( "member", s.active && !s.host );
		page.SetHasClass( "no-lobby", !s.active );
		ROWS.forEach( function ( r, i )
		{
			setText( list.rows[ i ].GetChild( 1 ), rowText( r[ 0 ] ) );
			list.rows[ i ].SetHasClass( "disabled", !rowEnabled( r[ 0 ] ) );
		} );
		buildRoster();
		if ( rosterOn && !roster.rows.length )
			setRoster( false );
		renderText();
		renderHints();
		renderChat();

		// settings can't change any more (a countdown's cancel brings them back)
		if ( fly && fly.id !== "menu" && !s.canEdit )
			closeFly();
		if ( fly )
			drawFly();
		if ( entry && ( entry.o.password ? !s.needPassword : !s.active ) )
			closeEntry();
		if ( s.phase === "STARTING" && ( !band || band.id !== "starting" ) )
		{
			closeEntry();
			closeFly();
			openBand( { id: "starting", title: "STARTING GAME", body: s.rulesetName + " on " + s.mapName + ".", keys: [ [ "B", "Leave", "back" ] ], no: leave } );
		}
		else if ( s.phase !== "STARTING" && band && band.id === "starting" )
			closeBand();
		if ( s.needPassword && !entry )
			ask( { title: "PASSWORD", body: ( s.target || "This lobby" ) + " needs a password." + ( /wrong/i.test( s.error ) ? " That one was wrong." : "" ),
				text: "", max: 63, mask: true, password: true, done: function ( t ) { return t ? M.password( t ) : "Type the password."; }, cancel: leave } );
	};

	M.start();
	list.apply();
	$.Schedule( 0.05, function ()
	{
		block.RemoveClass( "lk-out" );
		rosterEl.RemoveClass( "lk-out" );
		chatEl.RemoveClass( "lk-out" );
	} );

	return {
		// for tests: ui_eval <view> "LobbyLive.key('down')"
		key: function ( a ) { return K.input.act( a ); },
		state: function ()
		{
			return { row: ROWS[ list.focus ][ 0 ], roster: rosterOn ? roster.focus : -1, fly: fly ? fly.id : null, item: fly ? fly.focus : -1,
				col: fly && fly.inCol ? fly.colFocus : -1, band: band ? band.id : null, entry: entry ? entry.o.title : null, chatting: chatting,
				layers: K.input.layers.length, status: statusEl.text, rows: ROWS.map( function ( r ) { return rowText( r[ 0 ] ); } ) };
		}
	};
} )();
