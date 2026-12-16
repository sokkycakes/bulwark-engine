// Bulwark lobby template, ODST style: the campaign and Firefight party lobby
// with ODST's leaf flyouts (docs/spec/ui-lobby-template.md). ISC, see LICENSE.
//
// Behaviour follows the Halo 3: ODST lobby (pregame_lobby_campaign/_survival
// and the leaf screens): a flyout opens with its title tab on the row that
// opened it, takes the keys until A picks or B backs out, and writes its
// choice back into the row. Right moves focus to the roster cards, left
// returns. START counts down; the leader's X cancels, a member's X delays.
//
// DATA is placeholder content; a game replaces it (or the whole object)
// before the script runs, or edits it here.
var LobbyData = LobbyData || {};
var OdstLobby = ( function ()
{
	var K = LobbyKit, make = K.make, label = K.label;

	var DATA = LobbyData.odst || {
		missions: [ "Chapter 1", "Chapter 2", "Chapter 3", "Chapter 4", "Chapter 5", "Chapter 6", "Chapter 7", "Chapter 8", "Chapter 9", "Chapter 10" ],
		unlocked: 8,
		arenas: [ "Arena 1", "Arena 2", "Arena 3", "Arena 4", "Arena 5", "Arena 6", "Arena 7", "Arena 8", "Arena 1 (Night)", "Arena 3 (Night)" ],
		difficulties: [
			[ "Easy", "Enemies go down quickly and forgive mistakes." ],
			[ "Normal", "The intended challenge for a first run." ],
			[ "Heroic", "Smarter, tougher enemies that punish carelessness." ],
			[ "Legendary", "Every encounter is a fight for survival." ] ],
		primarySkulls: [ "Iron", "Black Eye", "Tough Luck", "Catch", "Fog", "Famine", "Thunderstorm", "Tilt" ],
		secondarySkulls: [ "Blind", "Cowbell", "Grunt Birthday", "IWHBYD" ],
		skullHelp: "A modifier that makes the game harder or stranger. A game names its own.",
		lobbies: [ [ "Campaign", "Take the party through the campaign together." ],
			[ "Firefight", "Hold out against waves of enemies with your party." ],
			[ "Theater", "Watch saved films with your party." ] ],
		networks: [ [ "Xbox LIVE", "This party is open to friends." ], [ "System Link", "This party is on the local network." ],
			[ "Offline", "This party is local to this console." ] ],
		scoring: [ [ "Off", "No score is kept." ], [ "Team", "The party shares one score." ], [ "Free for All", "Each player keeps their own score." ] ],
		players: [ { name: "Player 1", tag: "PLY1", color: "#c96a3a", talking: true } ],
		guestColors: [ "#3a7ac9", "#5aa04a", "#b5a03a" ],
		save: { mission: 1, when: "2 hours ago", scoring: "Team", difficulty: "Heroic" }
	};

	// ODST row offsets from lobby_ui_list.lst3 (origin 85,85); START sits alone
	// between the 238 and 270 lines
	var KINDS = {
		campaign: { title: "CAMPAIGN LOBBY", rows: [ "switch", "network", "skulls", "scoring", "mission", "difficulty", "start" ],
			offs: [ 0, 25, 53, 78, 103, 127, 157 ] },
		firefight: { title: "FIREFIGHT LOBBY", rows: [ "switch", "network", "skulls", "mission", "difficulty", "start" ],
			offs: [ 0, 25, 53, 78, 103, 157 ] }
	};
	var LINES = [ 83, 136, 238, 270, 549, 602 ];

	var st = {
		kind: "campaign",
		network: 0, scoring: 1, mission: 1, arena: 0, difficulty: 2,
		primary: [ false, false, false, true, false, false, false, false ],
		secondary: [ false, true, false, false ],
		players: DATA.players.slice(),
		leader: true,
		maxParty: 4,
		resume: 1           // 0 resume solo, 1 resume co-op, 2 replay
	};

	var canvas = $( "#Canvas" );
	var page = $( "#LobbyPage" );
	K.stage( $( "#Stage" ) );

	// --- static parts -------------------------------------------------------------------

	var channel = make( "Panel", canvas, "lk-layer lk-slide lk-out" );
	make( "Panel", channel, "od-channel" );
	var titleEl = label( channel, "od-title", "" );
	for ( var li = 0; li < LINES.length; li++ )
		make( "Panel", channel, "od-line", { y: LINES[ li ] } );
	var listEl = make( "Panel", channel, "lk-layer" );
	var leaderEl = label( channel, "od-leader lk-hidden", "" );
	var statusEl = label( channel, "od-status lk-wrap", "" );
	var imageEl = make( "Panel", channel, "lk-ph od-image" );
	label( imageEl, "lk-ph-text", "MISSION IMAGE" );
	var diffEl = make( "Panel", channel, "lk-ph od-diff-icon" );
	var diffText = label( diffEl, "lk-ph-text", "" );
	make( "Panel", channel, "od-strip" );
	var stripEls = [];
	for ( var sk = 0; sk < 14; sk++ )
		stripEls.push( make( "Panel", channel, "od-skull", { x: 84 + 32 * sk } ) );
	var levelEl = label( channel, "od-level", "" );
	var scoringEl = label( channel, "od-scoring", "" );
	var hintsEl = make( "Panel", channel, "lk-hints od-hints" );

	var rosterBox = make( "Panel", canvas, "lk-layer lk-fade lk-out" );
	var countEl = label( rosterBox, "od-count", "" );
	var cardsEl = make( "Panel", rosterBox, "lk-layer" );
	var flyLayer = make( "Panel", canvas, "lk-layer" );

	// --- values shown in rows -------------------------------------------------------------

	function skullSummary()
	{
		var p = st.primary.filter( Boolean ).length, s = st.secondary.filter( Boolean ).length;
		if ( st.kind === "firefight" )
			return s ? s + " Secondary" : "None";
		var parts = [];
		if ( p ) parts.push( p + " Primary" );
		if ( s ) parts.push( s + " Secondary" );
		return parts.length ? parts.join( ", " ) : "None";
	}
	function startText()
	{
		if ( st.kind === "firefight" )
			return "START FIREFIGHT";
		var coop = st.players.length > 1;
		if ( st.resume < 2 )
			return ( st.resume === 1 && coop ) || ( st.resume === 0 && !coop ) ?
				( coop ? "RESUME CO-OP GAME" : "RESUME SOLO GAME" ) : ( coop ? "START CO-OP GAME" : "START SOLO GAME" );
		return coop ? "START CO-OP GAME" : "START SOLO GAME";
	}
	function missionName() { return st.kind === "firefight" ? DATA.arenas[ st.arena ] : DATA.missions[ st.mission ]; }
	function rowText( id )
	{
		switch ( id )
		{
			case "switch": return [ "", "SWITCH LOBBY" ];
			case "network": return [ "NETWORK:", DATA.networks[ st.network ][ 0 ] ];
			case "skulls": return [ "SKULLS:", skullSummary() ];
			case "scoring": return [ "SCORING:", DATA.scoring[ st.scoring ][ 0 ] ];
			case "mission": return [ "MISSION:", missionName() ];
			case "difficulty": return [ "DIFFICULTY:", DATA.difficulties[ st.difficulty ][ 0 ] ];
			case "start": return [ "", startText() ];
		}
		return [ "", id ];
	}

	// --- the list -------------------------------------------------------------------------

	var list = null, rowIds = [], rowY = [];

	function buildList( focusId )
	{
		var kind = KINDS[ st.kind ];
		listEl.RemoveAndDeleteChildren();
		rowIds = kind.rows.slice();
		rowY = kind.offs.map( function ( o ) { return 85 + o; } );
		var rows = [];
		for ( var i = 0; i < rowIds.length; i++ )
		{
			var row = make( "Button", listEl, "od-row", { y: rowY[ i ], hit: true } );
			label( row, "od-label", "" );
			label( row, "od-value", "" );
			rows.push( row );
		}
		list = K.List( {
			rows: rows,
			focus: Math.max( 0, rowIds.indexOf( focusId || "start" ) ),
			onFocus: refreshStatus,
			disabled: function ( i ) { return !st.leader && rowIds[ i ] !== "switch" && rowIds[ i ] !== "start"; },
			onConfirm: function ( i ) { openRow( rowIds[ i ] ); }
		} );
		titleEl.text = kind.title;
		refresh();
	}

	function refresh()
	{
		for ( var i = 0; i < rowIds.length; i++ )
		{
			var t = rowText( rowIds[ i ] ), row = list.rows[ i ];
			row.GetChild( 0 ).text = t[ 0 ];
			row.GetChild( 0 ).SetHasClass( "lk-hidden", !t[ 0 ] );
			row.GetChild( 1 ).text = t[ 1 ];
			row.SetHasClass( "disabled", !st.leader && rowIds[ i ] !== "switch" && rowIds[ i ] !== "start" );
		}
		list.apply();
		var p = st.primary, s = st.secondary;
		for ( var k = 0; k < 14; k++ )
			stripEls[ k ].SetHasClass( "on", k < 8 ? p[ k ] && st.kind === "campaign" : !!s[ k - 8 ] );
		diffText.text = DATA.difficulties[ st.difficulty ][ 0 ].toUpperCase();
		levelEl.text = st.kind === "firefight" ? missionName() + " on " + DATA.difficulties[ st.difficulty ][ 0 ] : missionName();
		scoringEl.text = st.kind === "campaign" ? "Scoring " + DATA.scoring[ st.scoring ][ 0 ] : "";
		renderCards();
		renderHints();
		refreshStatus();
	}

	var countdown = K.Countdown( 5, function ( n )
	{
		statusEl.text = ( st.leader ? "Press X to cancel the countdown." : "Press X to delay the countdown." ) +
			"\nThe game starts in " + n + " second" + ( n === 1 ? "" : "s" ) + ".";
	}, function ()
	{
		K.hooks.send( "start", { kind: st.kind, mission: missionName(), difficulty: st.difficulty, players: st.players.length } );
		band( "STARTING GAME", missionName() + " on " + DATA.difficulties[ st.difficulty ][ 0 ] + ".", [ [ "B", "Back" ] ] );
		refreshStatus();
	} );

	function refreshStatus()
	{
		leaderEl.SetHasClass( "lk-hidden", st.leader );
		leaderEl.text = st.leader ? "" : st.players[ 0 ].name + " is your Party Leader.";
		page.SetHasClass( "member", !st.leader );
		if ( countdown.running )
			return;
		var onStart = list && rowIds[ list.focus ] === "start";
		if ( st.kind === "campaign" && st.players.length > 1 && onStart )
			statusEl.text = "NOTE: The current co-op game will overwrite any existing co-op progress you may have. This does not affect your single-player campaign progress.";
		else if ( !st.leader )
			statusEl.text = "Waiting for the party leader to start the game.";
		else
			statusEl.text = "Ready\n" + DATA.networks[ st.network ][ 1 ];
	}

	function renderHints()
	{
		var h = [ [ "START", "Settings" ], [ "A", "Select" ], [ "B", "Leave" ] ];
		if ( st.network === 0 )
			h.push( [ "Y", "Friends" ] );
		K.hints( hintsEl, h );
	}

	// --- roster ------------------------------------------------------------------------------

	var roster = null;

	function renderCards()
	{
		var keep = roster ? roster.focus : 0, wasActive = roster ? roster.active : false;
		cardsEl.RemoveAndDeleteChildren();
		var rows = [];
		for ( var i = 0; i < 4; i++ )
		{
			rows.push( K.odstCard( cardsEl, st.players[ i ], 803, 82 + 132 * i, i < st.maxParty ) );
		}
		roster = K.List( {
			rows: rows, focus: keep, wraps: false,
			onConfirm: function ( i )
			{
				if ( !st.players[ i ] && i < st.maxParty )
					addGuest();
				else if ( st.players[ i ] )
					K.hooks.send( "player", { slot: i, name: st.players[ i ].name } );
			}
		} );
		roster.setActive( wasActive );
		countEl.text = st.players.length + " Player" + ( st.players.length === 1 ? "" : "s" ) + " (" + st.maxParty + " max)";
	}

	function addGuest()
	{
		var n = st.players.length;
		if ( n >= st.maxParty )
			return;
		st.players.push( { name: st.players[ 0 ].name + " (" + n + ")", tag: "GST" + n, color: DATA.guestColors[ ( n - 1 ) % DATA.guestColors.length ] } );
		K.hooks.send( "join", { slot: n } );
		refresh();
	}

	// --- flyouts -----------------------------------------------------------------------------
	// A flyout is laid out as if its tab row were at y 0 and moved down to the
	// row that opened it (ODST shifts each leaf screen's bounds the same way).

	var fly = null;

	function Flyout( o )
	{
		// o: id, title, items [text...], step, tabSpans, block (bottom), column (bottom),
		//    colX (dark column start, default 580), focus, chosen, locked(i),
		//    onFocus(f, i), onAccept(i), on(action) -> true to swallow
		var y0 = o.y, step = o.step || 25;
		var f = { o: o };
		var el = make( "Panel", flyLayer, "od-fly lk-out", { x: 0, y: 0, w: 1152, h: 640 } );
		f.el = el;
		var colX = o.colX || 580, blockW = colX - 304;
		if ( o.tabSpans )
			make( "Panel", el, "od-grey", { x: 73, y: y0, w: colX - 73, h: 25 } );
		else
			make( "Panel", el, "od-grey", { x: 73, y: y0, w: 231, h: 25 } );
		var listTop = o.tabSpans ? y0 : y0;
		make( "Panel", el, "od-grey", { x: 304, y: o.tabSpans ? y0 + 25 : y0, w: blockW, h: o.block - ( o.tabSpans ? y0 + 25 : y0 ) } );
		f.column = make( "Panel", el, "od-darkcol", { x: colX, y: y0, w: 856 - colX, h: o.column - y0 } );
		label( el, "od-tab-title", o.title, { x: 83, y: y0 + 3 } );
		if ( o.fadeFrom )
		{
			make( "Panel", el, "od-fly-line", { x: 304, y: o.fadeFrom, w: blockW } );
			make( "Panel", el, "od-fly-fade", { x: 304, y: o.fadeFrom + 1, w: blockW, h: o.block - o.fadeFrom - 1 } );
		}
		f.body = make( "Panel", el, "lk-layer" );
		var rows = [];
		for ( var i = 0; i < ( o.items || [] ).length; i++ )
		{
			var r = make( "Button", el, "od-opt" + ( o.locked && o.locked( i ) ? " locked" : "" ) + ( i === o.chosen ? " chosen" : "" ),
				{ x: 304, y: listTop + i * step, w: blockW, hit: true } );
			label( r, "", o.items[ i ] );
			rows.push( r );
		}
		f.list = K.List( {
			rows: rows, focus: o.focus || 0, wraps: o.wraps !== undefined ? o.wraps : true,
			disabled: o.locked,
			onFocus: function ( i ) { if ( o.onFocus ) o.onFocus( f, i ); },
			onConfirm: function ( i ) { if ( o.onAccept ) o.onAccept( i ); }
		} );
		f.layer = {
			modal: true,
			on: function ( a )
			{
				if ( o.on && o.on( a ) )
					return true;
				switch ( a )
				{
					case "up": f.list.move( -1 ); return true;
					case "down": f.list.move( 1 ); return true;
					case "accept": f.list.confirm(); return true;
					case "back": closeFly(); return true;
				}
				return true;
			}
		};
		f.clearColumn = function () { f.body.RemoveAndDeleteChildren(); };
		return f;
	}

	function openFly( f )
	{
		closeFly( true );
		fly = f;
		page.AddClass( "flyout-open" );
		list.setActive( true );
		K.input.push( f.layer );
		f.list.apply();
		$.Schedule( 0, function () { f.el.RemoveClass( "lk-out" ); } );
		K.hooks.send( "flyout", { id: f.o.id } );
	}
	function closeFly( now )
	{
		if ( !fly )
			return;
		var f = fly;
		fly = null;
		K.input.pop( f.layer );
		page.RemoveClass( "flyout-open" );
		f.el.AddClass( "lk-out" );
		if ( now )
			f.el.DeleteAsync( 0 );
		else
			f.el.DeleteAsync( 0.16 );
		refresh();
	}

	function help( f, text, dark, x, y, w )
	{
		label( f.body, "od-help lk-wrap" + ( dark ? " od-help-dark" : "" ), text, { x: x || 599, y: y, w: w || 238 } );
	}
	function ph( parent, text, x, y, w, h )
	{
		var p = make( "Panel", parent, "lk-ph", { x: x, y: y, w: w, h: h } );
		label( p, "lk-ph-text", text );
		return p;
	}

	function rowAt( id ) { return rowY[ rowIds.indexOf( id ) ]; }

	function openRow( id )
	{
		if ( countdown.running && id !== "start" )
			return;
		switch ( id )
		{
			case "switch": return openSwitch();
			case "network": return openPick( "network", "NETWORK:", DATA.networks, st.network, function ( i ) { st.network = i; } );
			case "scoring": return openPick( "scoring", "SCORING:", DATA.scoring, st.scoring, function ( i ) { st.scoring = i; } );
			case "difficulty": return openDifficulty();
			case "skulls": return openSkulls();
			case "mission": return st.kind === "firefight" ? openArena() : openMission();
			case "start": return startGame();
		}
	}

	// Switch Lobby and the spinner lists (Scoring, Network) start their list in
	// the tab row, which spans the whole block
	function openSwitch()
	{
		var y = rowAt( "switch" ), names = DATA.lobbies.map( function ( l ) { return l[ 0 ]; } );
		var f = Flyout( { id: "switch_lobby", title: "SWITCH LOBBY", y: y, items: names, tabSpans: true,
			block: y + 175, column: y + 175, fadeFrom: y + 76, focus: st.kind === "firefight" ? 1 : 0,
			onFocus: function ( f, i ) { f.clearColumn(); help( f, DATA.lobbies[ i ][ 1 ], false, 599, y + 7 ); },
			onAccept: function ( i )
			{
				if ( i === 2 )
				{
					closeFly();
					band( "THEATER", "The template has no Theater lobby. A game opens its own here.", [ [ "B", "Back" ] ] );
					return;
				}
				var kind = i === 0 ? "campaign" : "firefight";
				closeFly();
				if ( kind !== st.kind )
					switchKind( kind );
			} } );
		openFly( f );
	}

	function openPick( id, title, items, cur, set )
	{
		var y = rowAt( id );
		var f = Flyout( { id: id, title: title, y: y, items: items.map( function ( x ) { return x[ 0 ]; } ), tabSpans: true,
			block: y + 125, column: y + 125, fadeFrom: y + 76, focus: cur, chosen: cur,
			onFocus: function ( f, i ) { f.clearColumn(); help( f, items[ i ][ 1 ], false, 599, y + 7 ); },
			onAccept: function ( i ) { set( i ); K.hooks.send( id, { value: items[ i ][ 0 ] } ); closeFly(); } } );
		openFly( f );
	}

	function openDifficulty()
	{
		var y = rowAt( "difficulty" );
		var f = Flyout( { id: "difficulty", title: "DIFFICULTY:", y: y, step: 26, items: DATA.difficulties.map( function ( d ) { return d[ 0 ]; } ),
			block: y + 263, column: y + 263, fadeFrom: y + 104, focus: st.difficulty, chosen: st.difficulty,
			onFocus: function ( f, i )
			{
				f.clearColumn();
				help( f, DATA.difficulties[ i ][ 1 ], true, 322, y + 111, 240 );
				ph( f.body, DATA.difficulties[ i ][ 0 ].toUpperCase() + " ICON", 603, y + 10, 230, 230 );
			},
			onAccept: function ( i ) { st.difficulty = i; K.hooks.send( "difficulty", { value: i } ); closeFly(); } } );
		openFly( f );
	}

	// Mission: Resume Solo / Resume Co-op / Replay Mission; Replay opens the
	// mission column on the right (right moves into it, left back out)
	function openMission()
	{
		var y = rowAt( "mission" );
		var inCol = false, colList = null, colRows = [];
		var f = Flyout( { id: "mission", title: "MISSION:", y: y, step: 26, items: [ "Resume Solo Game", "Resume Co-op Game", "Replay Mission" ],
			block: y + 449, column: y + 449, fadeFrom: y + 80, focus: st.resume, chosen: st.resume,
			onFocus: function ( f, i ) { drawMission( f, i ); },
			onAccept: function ( i )
			{
				if ( i === 2 )
				{
					enterColumn();
					return;
				}
				st.resume = i;
				st.mission = DATA.save.mission;
				K.hooks.send( "mission", { resume: i === 0 ? "solo" : "coop" } );
				closeFly();
			},
			on: function ( a )
			{
				if ( inCol )
				{
					if ( a === "up" ) { colList.move( -1 ); return true; }
					if ( a === "down" ) { colList.move( 1 ); return true; }
					if ( a === "accept" ) { colList.confirm(); return true; }
					if ( a === "left" || a === "back" ) { inCol = false; colList.setActive( false ); f.list.setActive( true ); return true; }
					return true;
				}
				if ( a === "right" && f.list.focus === 2 ) { enterColumn(); return true; }
				return false;
			} } );
		function enterColumn()
		{
			if ( !colList )
				return;
			inCol = true;
			f.list.setActive( false );
			f.list.rows[ 2 ].AddClass( "focused" );
			colList.setActive( true );
		}
		function drawMission( f, i )
		{
			f.clearColumn();
			colList = null;
			if ( i === 2 )
			{
				make( "Panel", f.body, "od-grey", { x: 580, y: y, w: 276, h: 260 } );
				colRows = [];
				for ( var m = 0; m < DATA.missions.length; m++ )
				{
					var r = make( "Button", f.body, "od-opt" + ( m >= DATA.unlocked ? " locked" : "" ) + ( m === st.mission ? " chosen" : "" ),
						{ x: 580, y: y + 26 * m, w: 276, hit: true } );
					label( r, "", DATA.missions[ m ] + ( m >= DATA.unlocked ? "  (locked)" : "" ) );
					colRows.push( r );
				}
				colList = K.List( { rows: colRows, focus: st.mission, wraps: true,
					disabled: function ( m ) { return m >= DATA.unlocked; },
					onConfirm: function ( m )
					{
						st.mission = m;
						st.resume = 2;
						K.hooks.send( "mission", { replay: m } );
						closeFly();
					} } );
				colList.setActive( false );
				ph( f.body, "MISSION IMAGE", 591, y + 273, 255, 94 );
				help( f, "Last played: today", false, 599, y + 374 );
				ph( f.body, "SOLO BEST", 312, y + 250, 131, 141 );
				ph( f.body, "CO-OP BEST", 444, y + 250, 131, 141 );
			}
			else
			{
				ph( f.body, "SAVED MISSION IMAGE", 591, y + 13, 255, 94 );
				help( f, DATA.missions[ DATA.save.mission ] + ": continue from the last checkpoint.", false, 599, y + 117 );
				var kv = [ [ "SAVED:", DATA.save.when ], [ "SCORING:", DATA.save.scoring ], [ "DIFFICULTY:", DATA.save.difficulty ], [ "SKULLS:", skullSummary() ] ];
				for ( var k = 0; k < kv.length; k++ )
				{
					label( f.body, "lk-sub od-kv-key", kv[ k ][ 0 ], { x: 599, y: y + 207 + 25 * k } );
					label( f.body, "od-kv-val", kv[ k ][ 1 ], { x: 700, y: y + 209 + 25 * k } );
				}
				if ( i === 1 )
					help( f, "Note: the saved game you use will overwrite the co-op checkpoints of everyone else in the party.", true, 322, y + 115, 240 );
			}
		}
		openFly( f );
	}

	function openArena()
	{
		var y = rowAt( "mission" );
		var f = Flyout( { id: "arena", title: "MISSION:", y: y, step: 26, items: DATA.arenas,
			block: y + 260, column: y + 260, focus: st.arena, chosen: st.arena,
			onFocus: function ( f, i )
			{
				f.clearColumn();
				ph( f.body, "ARENA IMAGE", 591, y + 11, 255, 94 );
				help( f, DATA.arenas[ i ] + ": hold out against wave after wave.", false, 599, y + 113 );
			},
			onAccept: function ( i ) { st.arena = i; K.hooks.send( "arena", { value: i } ); closeFly(); } } );
		openFly( f );
	}

	// Skulls: 8 primary in a 4 x 2 grid and 4 secondary below, 75 x 70 cells.
	// A toggles the focused skull; B closes. Firefight only offers secondaries.
	function openSkulls()
	{
		var y = rowAt( "skulls" );
		var ff = st.kind === "firefight";
		var f = Flyout( { id: "skulls", title: "SKULLS:", y: y, items: [], block: y + 347, column: y + 347, colX: 628 } );
		var cells = [], kinds = [];
		for ( var i = 0; i < 12; i++ )
		{
			var prim = i < 8, x = 328 + 75 * ( prim ? i % 4 : i - 8 ), cy = y + 16 + ( prim ? 70 * Math.floor( i / 4 ) : 156 );
			var c = make( "Button", f.el, "od-skullcell" + ( ( prim ? st.primary[ i ] : st.secondary[ i - 8 ] ) ? " on" : "" ) + ( prim && ff ? " lk-hidden" : "" ),
				{ x: x, y: cy, hit: true } );
			cells.push( c );
			kinds.push( prim ? [ "p", i ] : [ "s", i - 8 ] );
		}
		make( "Panel", f.el, "od-fly-line", { x: 304, y: y + 214, w: 324 } );
		make( "Panel", f.el, "od-fly-line", { x: 304, y: y + 313, w: 324 } );
		var hk = make( "Panel", f.el, "lk-hints", { x: 321, y: y + 320 } );
		K.hints( hk, [ [ "A", "Select" ], [ "B", "Back" ] ] );
		var focus = ff ? 8 : 3;
		function name( i ) { return kinds[ i ][ 0 ] === "p" ? DATA.primarySkulls[ kinds[ i ][ 1 ] ] : DATA.secondarySkulls[ kinds[ i ][ 1 ] ]; }
		function on( i ) { return kinds[ i ][ 0 ] === "p" ? st.primary[ kinds[ i ][ 1 ] ] : st.secondary[ kinds[ i ][ 1 ] ]; }
		function show()
		{
			for ( var i = 0; i < cells.length; i++ )
			{
				cells[ i ].SetHasClass( "focused", i === focus );
				cells[ i ].SetHasClass( "on", !!on( i ) );
			}
			f.clearColumn();
			ph( f.body, "SKULL", 655, y + 24, 170, 170 );
			label( f.body, "lk-bold", name( focus ).toUpperCase(), { x: 655, y: y + 205, style: "font-size:16px;color:#e6ecf7;" } );
			label( f.body, "lk-sub od-kv-key", "STATUS:", { x: 655, y: y + 226 } );
			label( f.body, "od-kv-val", on( focus ) ? "On" : "Off", { x: 730, y: y + 228 } );
			help( f, DATA.skullHelp, false, 655, y + 251, 190 );
		}
		function toggle( i )
		{
			var k = kinds[ i ];
			if ( k[ 0 ] === "p" ) st.primary[ k[ 1 ] ] = !st.primary[ k[ 1 ] ];
			else st.secondary[ k[ 1 ] ] = !st.secondary[ k[ 1 ] ];
			K.hooks.send( "skull", { kind: k[ 0 ] === "p" ? "primary" : "secondary", index: k[ 1 ], on: !!on( i ) } );
			show();
			refresh();
		}
		function move( dx, dy )
		{
			var prim = focus < 8, col = prim ? focus % 4 : focus - 8, row = prim ? Math.floor( focus / 4 ) : 2;
			col = ( col + dx + 4 ) % 4;
			row = row + dy;
			var minRow = ff ? 2 : 0;
			if ( row < minRow ) row = 2;
			if ( row > 2 ) row = minRow;
			focus = row < 2 ? row * 4 + col : 8 + col;
			show();
		}
		for ( var c2 = 0; c2 < cells.length; c2++ )
			( function ( i )
			{
				cells[ i ].SetPanelEvent( "onactivate", function () { if ( focus === i ) toggle( i ); else { focus = i; show(); } } );
			} )( c2 );
		f.o.on = function ( a )
		{
			switch ( a )
			{
				case "up": move( 0, -1 ); return true;
				case "down": move( 0, 1 ); return true;
				case "left": move( -1, 0 ); return true;
				case "right": move( 1, 0 ); return true;
				case "accept": toggle( focus ); return true;
			}
			return false;
		};
		show();
		openFly( f );
	}

	// --- maximum party size: the band dialog -------------------------------------------------

	function openPartySize()
	{
		// the band spans the whole stage, so the dialog sits on the stage with
		// its own 1152 x 640 canvas inside
		var outer = make( "Panel", $( "#Stage" ), "od-fly od-dialog lk-out", { w: 1280, h: 720 } );
		make( "Panel", outer, "od-scrim" );
		make( "Panel", outer, "od-dialog-band" );
		var el = make( "Panel", outer, "lk-canvas" );
		label( el, "lk-head", "MAXIMUM PARTY SIZE", { x: 380, y: 184, style: "font-size:30px;color:#e6ecf7;" } );
		label( el, "lk-wrap", "The maximum party size limits how many players may join your party. Close the party to new players at the far right of the slider.",
			{ x: 380, y: 226, w: 390, style: "color:#a9c4e0;" } );
		make( "Panel", el, "od-slider-field" );
		var cells = [];
		for ( var i = 0; i < 5; i++ )
			cells.push( make( "Panel", el, "od-slider-cell" + ( i < st.players.length ? " taken" : "" ), { x: 406 + 28 * i } ) );
		var valEl = label( el, "", "", { x: 461, y: 377, w: 80, style: "font-size:16px;text-align:center;color:#e6ecf7;" } );
		label( el, "", "Current Players in Party: " + st.players.length, { x: 380, y: 407, style: "color:#76a1d3;" } );
		var hk = make( "Panel", el, "lk-hints", { x: 295, y: 432 } );
		K.hints( hk, [ [ "A", "Select" ], [ "B", "Cancel" ] ] );
		var at = st.maxParty >= 5 ? 4 : st.maxParty - 1;
		function show()
		{
			for ( var i = 0; i < 5; i++ )
				cells[ i ].SetHasClass( "focused", i === at );
			valEl.text = at === 4 ? "Closed" : String( at + 1 );
		}
		var layer = {
			modal: true,
			on: function ( a )
			{
				if ( a === "left" ) at = Math.max( st.players.length - 1, at - 1 );
				else if ( a === "right" ) at = Math.min( 4, at + 1 );
				else if ( a === "accept" ) { st.maxParty = at === 4 ? st.players.length : at + 1; K.hooks.send( "max_party", { value: at === 4 ? "closed" : at + 1 } ); close(); return true; }
				else if ( a === "back" ) { close(); return true; }
				show();
				return true;
			}
		};
		function close()
		{
			K.input.pop( layer );
			outer.AddClass( "lk-out" );
			outer.DeleteAsync( 0.16 );
			refresh();
		}
		show();
		K.input.push( layer );
		$.Schedule( 0, function () { outer.RemoveClass( "lk-out" ); } );
	}

	// Settings (Start): a small flyout at the top row; the template's only
	// setting is the party size
	function openSettings()
	{
		var f = Flyout( { id: "settings", title: "SETTINGS", y: 85, items: [ "Maximum Party Size", "Leave Lobby" ], tabSpans: true,
			block: 85 + 100, column: 85 + 100, focus: 0,
			onFocus: function ( f, i )
			{
				f.clearColumn();
				help( f, i === 0 ? "Limit or close the party to new players." : "Leave the party and return to the main menu.", false, 599, 92 );
			},
			onAccept: function ( i )
			{
				closeFly();
				if ( i === 0 )
					openPartySize();
				else
					leave();
			} } );
		openFly( f );
	}

	// --- message band (STARTING GAME, notices) -----------------------------------------------

	function band( title, body, keys ) { K.band( $( "#Stage" ), title, body, keys ); }

	// --- start, leave, switch -----------------------------------------------------------------

	function startGame()
	{
		if ( countdown.running )
			return;
		K.hooks.send( "countdown", { seconds: 5 } );
		countdown.start();
	}

	function leave()
	{
		K.hooks.send( "leave", {} );
		channel.AddClass( "lk-out" );
		rosterBox.AddClass( "lk-out" );
		K.input.lock( K.BEAT );
		$.Schedule( K.BEAT / 1000 + 0.1, function () { enter(); } );
	}

	// switching lobby plays the leave and enter moves around the rebuild
	function switchKind( kind )
	{
		channel.AddClass( "lk-out" );
		K.input.lock( K.BEAT * 2 );
		$.Schedule( 0.35, function ()
		{
			st.kind = kind;
			buildList( "switch" );
			K.hooks.send( "switch_lobby", { kind: kind } );
			channel.RemoveClass( "lk-out" );
		} );
	}

	// --- the lobby's own keys -------------------------------------------------------------------

	var lobbyLayer = {
		on: function ( a )
		{
			var onRoster = roster.active;
			switch ( a )
			{
				case "up": ( onRoster ? roster : list ).move( -1 ); break;
				case "down": ( onRoster ? roster : list ).move( 1 ); break;
				case "right": if ( !onRoster ) { list.setActive( false ); roster.setActive( true ); } break;
				case "left": if ( onRoster ) { roster.setActive( false ); list.setActive( true ); } break;
				case "accept": ( onRoster ? roster : list ).confirm(); break;
				case "back":
					if ( onRoster ) { roster.setActive( false ); list.setActive( true ); }
					else if ( countdown.running && st.leader ) { countdown.cancel(); refreshStatus(); }
					else leave();
					break;
				case "x":
					if ( countdown.running )
					{
						if ( st.leader ) { countdown.cancel(); K.hooks.send( "countdown_cancel", {} ); refreshStatus(); }
						else { countdown.delay( 3 ); K.hooks.send( "countdown_delay", {} ); }
					}
					break;
				case "y": if ( st.network === 0 ) band( "FRIENDS", "A game opens its friends list here.", [ [ "B", "Back" ] ] ); break;
				case "start": openSettings(); break;
			}
			return true;
		}
	};

	function enter()
	{
		channel.AddClass( "lk-out" );
		rosterBox.AddClass( "lk-out" );
		K.input.lock( K.BEAT );
		$.Schedule( 0.05, function ()
		{
			channel.RemoveClass( "lk-out" );
			rosterBox.RemoveClass( "lk-out" );
		} );
	}

	buildList( "start" );
	K.input.push( lobbyLayer );
	enter();

	return {
		// for games and tests (ui_eval <view> "OdstLobby.key('down')")
		key: function ( a ) { return K.input.act( a ); },
		setLeader: function ( on ) { st.leader = !!on; refresh(); },
		addPlayer: function ( name ) { st.players.push( { name: name, tag: "PLY" + ( st.players.length + 1 ), color: DATA.guestColors[ ( st.players.length - 1 ) % 3 ] } ); refresh(); },
		setTalking: function ( slot, on ) { if ( st.players[ slot ] ) { st.players[ slot ].talking = !!on; renderCards(); } },
		state: function ()
		{
			return { kind: st.kind, focus: rowIds[ list.focus ], roster: roster.active ? roster.focus : -1, flyout: fly ? fly.o.id : null,
				layers: K.input.layers.length, countdown: countdown.running, players: st.players.length, maxParty: st.maxParty,
				rows: rowIds.map( rowText ) };
		}
	};
} )();
