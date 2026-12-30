// Bulwark lobby template, Reach style: the campaign / Firefight party lobby
// (docs/spec/ui-lobby-template.md). ISC, see LICENSE.
//
// Behaviour follows Halo: Reach's campaign_lobby / firefight_lobby (CUI):
// the list wraps and starts on START GAME; each row has a help line; right
// hands focus to the roster (right_focus_to), which slides left while the
// data block slides out to x-610 and fades (datablock_slide_out, 600 ms) and
// the player details fade in; left or B brings it back (datablock_slide_in,
// 400 ms). Picking a row opens its select screen in the data block's place.
// START GAME runs the countdown; the leader's X cancels it.
//
// Set LobbyOptions.nameplate = "odst" before this script (layout/lobby/
// combined.xml does) to draw the local player as ODST's tall nameplate.
var LobbyData = LobbyData || {};
var LobbyOptions = LobbyOptions || {};
var ReachLobby = ( function ()
{
	var K = LobbyKit, make = K.make, label = K.label;
	var CARD = LobbyOptions.nameplate === "odst";

	var DATA = LobbyData.reach || {
		kinds: {
			campaign: { title: "CAMPAIGN", rows: [
				[ "mission", "MISSION", "Choose which mission you want to play." ],
				[ "skulls", "SKULLS", "Skulls change how the game plays: often harder, sometimes stranger." ],
				[ "difficulty", "DIFFICULTY", "Choose how difficult you want the game to be." ],
				[ "scoring", "SCORING", "Turn on scoring for the party." ],
				[ "start", "START GAME", "Start the selected mission." ] ] },
			firefight: { title: "FIREFIGHT", rows: [
				[ "gametype", "GAME TYPE", "Choose the Firefight game type you would like to play." ],
				[ "arena", "MISSION", "Choose the Firefight mission you would like to play." ],
				[ "difficulty", "DIFFICULTY", "Choose the difficulty level for your Firefight game." ],
				[ "options", "GAME OPTIONS", "Change the rules for the game." ],
				[ "start", "START GAME", "Start the selected mission." ] ] }
		},
		missions: [ "Chapter 1", "Chapter 2", "Chapter 3", "Chapter 4", "Chapter 5", "Chapter 6", "Chapter 7", "Chapter 8" ],
		arenas: [ "Arena 1", "Arena 2", "Arena 3", "Arena 4", "Arena 5", "Arena 6" ],
		gametypes: [ "Firefight", "Score Attack", "Survival" ],
		difficulties: [ "EASY", "NORMAL", "HEROIC", "LEGENDARY" ],
		scoring: [ "OFF", "TEAM", "FREE FOR ALL" ],
		skulls: [ "Iron", "Black Eye", "Tough Luck", "Catch", "Cloud", "Famine", "Thunderstorm", "Tilt", "Mythic" ],
		privacy: [ "This party is open to friends.", "This party is invite only.", "This party is on System Link.",
			"This party is local to this console." ],
		networks: [ "Xbox LIVE: Friends", "Xbox LIVE: Invite Only", "System Link", "Offline" ],
		players: [ { name: "Player 1", tag: "PLY1", color: "#c96a3a", talking: true, rank: "Lieutenant" } ],
		guestColors: [ "#3a7ac9", "#5aa04a", "#b5a03a" ],
		stats: [ [ "Campaign Progress", "Normal: 6 of 8" ], [ "Credits", "120,000 cR" ], [ "Last Played", "Today" ],
			[ "Games Won", "57" ], [ "Commendations", "12" ] ]
	};

	var st = { kind: "campaign", mission: 0, arena: 0, gametype: 0, difficulty: 1, scoring: 0, network: 3,
		skulls: [], players: DATA.players.slice(), leader: true, maxParty: 4 };
	for ( var s0 = 0; s0 < DATA.skulls.length; s0++ )
		st.skulls.push( false );

	var stageEl = $( "#Stage" );
	var page = $( "#LobbyPage" );
	K.stage( stageEl );

	// --- data block ---------------------------------------------------------------------

	var block = make( "Panel", stageEl, "rc-block lk-out" );
	label( make( "Panel", block, "lk-ph rc-map" ), "lk-ph-text", "MAP / MISSION IMAGE" );
	make( "Panel", make( "Panel", block, "rc-progress" ), "rc-progress-fill", { w: 430 } );
	var titleEl = label( block, "rc-title", "" );
	label( block, "rc-breadcrumb", "MAIN MENU" );
	var privacyEl = label( block, "rc-privacy", "" );
	var statusEl = label( block, "rc-status", "" );
	var countEl = label( block, "rc-countdown", "" );
	make( "Panel", block, "rc-rule" );
	var rowsEl = make( "Panel", block, "", { w: 660, h: 720 } );
	var helpEl = label( block, "rc-help lk-wrap", "" );
	var hintsEl = make( "Panel", stageEl, "lk-hints rc-hints" );

	var list = null, rowIds = [];

	function valueOf( id )
	{
		switch ( id )
		{
			case "mission": return DATA.missions[ st.mission ].toUpperCase();
			case "arena": return DATA.arenas[ st.arena ].toUpperCase();
			case "gametype": return DATA.gametypes[ st.gametype ].toUpperCase();
			case "difficulty": return DATA.difficulties[ st.difficulty ];
			case "scoring": return DATA.scoring[ st.scoring ];
			case "skulls":
				var n = st.skulls.filter( Boolean ).length;
				return n ? n + " ON" : "NONE";
		}
		return "";
	}

	function buildRows( focusId )
	{
		var kind = DATA.kinds[ st.kind ];
		rowsEl.RemoveAndDeleteChildren();
		rowIds = [];
		var rows = [];
		for ( var i = 0; i < kind.rows.length; i++ )
		{
			var r = kind.rows[ i ];
			rowIds.push( r[ 0 ] );
			var row = make( "Button", rowsEl, "rc-row", { y: 423 + 28 * i, hit: true } );
			label( row, r[ 0 ] === "start" ? "" : "rc-label", r[ 1 ] );
			label( row, "rc-value", "" );
			rows.push( row );
		}
		list = K.List( { rows: rows, focus: Math.max( 0, rowIds.indexOf( focusId || "start" ) ),
			onFocus: function ( i ) { helpEl.text = kind.rows[ i ][ 2 ]; },
			disabled: function ( i ) { return !st.leader && rowIds[ i ] !== "start"; },
			onConfirm: function ( i ) { openRow( rowIds[ i ] ); } } );
		titleEl.text = kind.title;
		refresh();
	}

	function refresh()
	{
		for ( var i = 0; i < rowIds.length; i++ )
			list.rows[ i ].GetChild( 1 ).text = valueOf( rowIds[ i ] );
		list.apply();
		privacyEl.text = DATA.privacy[ st.network ];
		if ( !countdown.running )
		{
			statusEl.text = st.leader ? "Ready" : st.players[ 0 ].name + " is the party leader.";
			countEl.text = "";
		}
		renderRoster();
		renderHints();
	}

	function renderHints()
	{
		var h = rosterFocused ? [ [ "A", "Select" ], [ "B", "Back" ], [ "Y", "Select Network" ], [ "START", "Menu" ] ] :
			[ [ "A", "Select" ], [ "B", "Back" ], [ "Y", "Select Network" ], [ "START", "Menu" ] ];
		if ( countdown.running )
			h = [ [ "X", st.leader ? "Cancel" : "Delay" ] ].concat( h );
		K.hints( hintsEl, h );
	}

	// --- roster ------------------------------------------------------------------------------

	var rosterEl = make( "Panel", stageEl, "rc-roster" );
	var details = make( "Panel", stageEl, "rc-details" );
	var roster = null, rosterFocused = false;

	function renderRoster()
	{
		var keep = roster ? roster.focus : 0;
		rosterEl.RemoveAndDeleteChildren();
		var head = make( "Panel", rosterEl, "rc-header" );
		label( head, "", "MY PARTY" );
		label( head, "rc-header-count", st.players.length + "/" + st.maxParty );
		var rows = [], y = 63;
		var slots = Math.max( st.maxParty, st.players.length );
		for ( var i = 0; i < slots; i++ )
		{
			var p = st.players[ i ];
			if ( CARD && i === 0 && p )
			{
				// the ODST nameplate for the local player; the slim rows follow it
				rows.push( K.odstCard( rosterEl, p, 33, 69, false ) );
				y = 69 + 124 + 3;
				continue;
			}
			var slot = make( "Button", rosterEl, "rc-slot" + ( p ? "" : " open" ), { y: y + ( i && !CARD ? 2 : 0 ), hit: true } );
			if ( p )
			{
				label( make( "Panel", slot, "lk-ph rc-slot-rank" ), "lk-ph-text", "R" );
				label( make( "Panel", slot, "lk-ph rc-slot-emb" ), "lk-ph-text", "E" );
			}
			label( slot, "rc-slot-name", p ? p.name : "Open" );
			rows.push( slot );
			y += CARD ? 30 : 28;
		}
		var bracketH = CARD ? 124 + 3 + 30 * ( st.players.length - 1 ) - 4 : 28 * st.players.length;
		make( "Panel", rosterEl, "rc-bracket", { y: CARD ? 69 : 63, h: bracketH } );
		roster = K.List( { rows: rows, focus: Math.min( keep, rows.length - 1 ), wraps: false,
			onFocus: showDetails,
			onConfirm: function ( i )
			{
				if ( !st.players[ i ] )
					addGuest();
				else
					K.hooks.send( "player", { slot: i, name: st.players[ i ].name } );
			} } );
		roster.setActive( rosterFocused );
	}

	function showDetails( i )
	{
		details.RemoveAndDeleteChildren();
		var p = st.players[ i ];
		if ( !p )
		{
			label( details, "rc-d-name", "OPEN SLOT" );
			label( details, "rc-d-sub lk-wrap", "Press A to sign in a guest on this console.", { w: 400 } );
			return;
		}
		label( details, "rc-d-name", p.name.toUpperCase() );
		label( details, "rc-d-sub", "SERVICE TAG: " + p.tag + "  ·  " + ( p.rank || "Recruit" ).toUpperCase() );
		label( make( "Panel", details, "lk-ph", { x: 230, y: 106, w: 210, h: 440 } ), "lk-ph-text", "PLAYER MODEL" );
		for ( var k = 0; k < DATA.stats.length; k++ )
		{
			label( details, "rc-d-key", DATA.stats[ k ][ 0 ], { y: 108 + 48 * k } );
			label( details, "rc-d-val", DATA.stats[ k ][ 1 ], { y: 126 + 48 * k } );
		}
	}

	function focusRoster( on )
	{
		if ( on === rosterFocused )
			return;
		rosterFocused = on;
		page.SetHasClass( "roster-focus", on );
		block.SetHasClass( "lk-out", on );
		list.setActive( !on );
		roster.setActive( on );
		if ( on )
			showDetails( roster.focus );
		renderHints();
		K.input.lock( on ? 300 : 200 );
		K.hooks.send( "roster_focus", { on: on } );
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

	// --- pickers: the select screens --------------------------------------------------------
	// The data block slides out and the picker slides in in its place, with
	// its own title and list in the block's positions; B slides back.

	var picker = null;

	function Picker( o )
	{
		// o: id, title, crumb, items [ [text, value, help] ], focus, onAccept(i), on(a), multi
		var el = make( "Panel", stageEl, "rc-picker lk-out" );
		label( make( "Panel", el, "lk-ph rc-map" ), "lk-ph-text", o.image || "PREVIEW" );
		label( el, "rc-pick-crumb", ( o.crumb || DATA.kinds[ st.kind ].title ) + "  >" );
		label( el, "rc-title", o.title );
		var help = label( el, "rc-help lk-wrap", "" );
		var rows = [];
		var top = 423 - 28 * Math.max( 0, o.items.length - 5 );
		if ( top < 300 ) top = 300;
		make( "Panel", el, "rc-rule", { y: top - 2 } );
		for ( var i = 0; i < o.items.length; i++ )
		{
			var r = make( "Button", el, "rc-row", { y: top + 28 * i, hit: true } );
			label( r, "rc-label", o.items[ i ][ 0 ] );
			label( r, "rc-value", o.items[ i ][ 1 ] || "" );
			rows.push( r );
		}
		var p = { o: o, el: el, help: help };
		p.list = K.List( { rows: rows, focus: o.focus || 0,
			onFocus: function ( i ) { help.text = o.items[ i ][ 2 ] || ""; },
			onConfirm: function ( i ) { o.onAccept( i, p ); } } );
		p.layer = { modal: true, id: o.id, on: function ( a )
		{
			if ( o.on && o.on( a, p ) )
				return true;
			if ( a === "up" ) p.list.move( -1 );
			else if ( a === "down" ) p.list.move( 1 );
			else if ( a === "accept" ) p.list.confirm();
			else if ( a === "back" ) closePicker();
			return true;
		} };
		return p;
	}

	function openPicker( p )
	{
		picker = p;
		block.AddClass( "lk-out" );
		K.input.push( p.layer );
		K.input.lock( 600 );
		p.list.apply();
		$.Schedule( 0, function () { p.el.RemoveClass( "lk-out" ); } );
		K.hooks.send( "picker", { id: p.o.id } );
	}
	function closePicker()
	{
		if ( !picker )
			return;
		var p = picker;
		picker = null;
		K.input.pop( p.layer );
		p.el.AddClass( "lk-out" );
		p.el.DeleteAsync( 0.6 );
		K.input.lock( 400 );
		$.Schedule( 0.2, function () { block.RemoveClass( "lk-out" ); } );
		refresh();
	}

	function choose( id, title, names, cur, set, helpFor )
	{
		openPicker( Picker( { id: id, title: title, focus: cur,
			items: names.map( function ( n, i ) { return [ n.toUpperCase(), i === cur ? "CURRENT" : "", helpFor ? helpFor( i ) : "" ]; } ),
			onAccept: function ( i ) { set( i ); K.hooks.send( id, { value: i } ); closePicker(); } } ) );
	}

	function openSkulls()
	{
		var items = DATA.skulls.map( function ( n, i ) { return [ n.toUpperCase(), st.skulls[ i ] ? "ON" : "OFF", "A turns this skull on or off." ]; } );
		openPicker( Picker( { id: "skulls", title: "SKULLS", items: items, image: "SKULL",
			onAccept: function ( i, p )
			{
				st.skulls[ i ] = !st.skulls[ i ];
				p.list.rows[ i ].GetChild( 1 ).text = st.skulls[ i ] ? "ON" : "OFF";
				K.hooks.send( "skull", { index: i, on: st.skulls[ i ] } );
			} } ) );
	}

	function openRow( id )
	{
		if ( countdown.running && id !== "start" )
			return;
		switch ( id )
		{
			case "mission": return choose( "mission", "SELECT MISSION", DATA.missions, st.mission, function ( i ) { st.mission = i; } );
			case "arena": return choose( "arena", "SELECT MISSION", DATA.arenas, st.arena, function ( i ) { st.arena = i; } );
			case "gametype": return choose( "gametype", "GAME TYPE", DATA.gametypes, st.gametype, function ( i ) { st.gametype = i; } );
			case "difficulty": return choose( "difficulty", "DIFFICULTY", DATA.difficulties, st.difficulty, function ( i ) { st.difficulty = i; } );
			case "scoring": return choose( "scoring", "SCORING", DATA.scoring, st.scoring, function ( i ) { st.scoring = i; } );
			case "skulls": return openSkulls();
			case "options": return K.band( stageEl, "GAME OPTIONS", "A game puts its rule editor here.", [ [ "B", "Back" ] ] );
			case "start": return startGame();
		}
	}

	// --- countdown -------------------------------------------------------------------------------

	var countdown = K.Countdown( 5, function ( n )
	{
		statusEl.text = st.leader ? "Press X to cancel the countdown" : "Press X to delay the countdown.";
		countEl.text = String( n );
	}, function ()
	{
		countEl.text = "";
		statusEl.text = "Starting...";
		K.hooks.send( "start", { kind: st.kind, players: st.players.length } );
		K.band( stageEl, "STARTING GAME", ( st.kind === "firefight" ? DATA.arenas[ st.arena ] : DATA.missions[ st.mission ] ) + " on " +
			DATA.difficulties[ st.difficulty ] + ".", [ [ "B", "Back" ] ] );
		refresh();
	} );

	function startGame()
	{
		if ( countdown.running )
			return;
		countdown.start();
		K.hooks.send( "countdown", { seconds: 5 } );
		renderHints();
	}
	function stopCountdown()
	{
		countdown.cancel();
		K.hooks.send( "countdown_cancel", {} );
		refresh();
	}

	// Menu (Start): switch between the campaign and Firefight lobbies
	function openMenu()
	{
		openPicker( Picker( { id: "menu", title: "LOBBY", crumb: "MAIN MENU", items: [
			[ "CAMPAIGN", st.kind === "campaign" ? "CURRENT" : "", "Play the campaign with your party." ],
			[ "FIREFIGHT", st.kind === "firefight" ? "CURRENT" : "", "Survive waves of enemies with your party." ],
			[ "LEAVE LOBBY", "", "Leave the party." ] ],
			focus: st.kind === "campaign" ? 0 : 1,
			onAccept: function ( i )
			{
				closePicker();
				if ( i === 2 )
				{
					K.hooks.send( "leave", {} );
					return;
				}
				var kind = i === 0 ? "campaign" : "firefight";
				if ( kind !== st.kind )
				{
					st.kind = kind;
					buildRows( "start" );
					K.hooks.send( "switch_lobby", { kind: kind } );
				}
			} } ) );
	}

	var lobbyLayer = { id: "lobby", on: function ( a )
	{
		var l = rosterFocused ? roster : list;
		switch ( a )
		{
			case "up": l.move( -1 ); break;
			case "down": l.move( 1 ); break;
			case "right": if ( !rosterFocused ) focusRoster( true ); break;
			case "left": if ( rosterFocused ) focusRoster( false ); break;
			case "accept": l.confirm(); break;
			case "back":
				if ( rosterFocused ) focusRoster( false );
				else if ( countdown.running && st.leader ) stopCountdown();
				else K.hooks.send( "back", {} );
				break;
			case "x":
				if ( countdown.running )
				{
					if ( st.leader ) stopCountdown();
					else { countdown.delay( 3 ); K.hooks.send( "countdown_delay", {} ); }
				}
				break;
			case "y": choose( "network", "SELECT NETWORK", DATA.networks, st.network, function ( i ) { st.network = i; } ); break;
			case "start": openMenu(); break;
		}
		return true;
	} };

	buildRows( "start" );
	K.input.push( lobbyLayer );
	K.input.lock( 500 );
	$.Schedule( 0.05, function () { block.RemoveClass( "lk-out" ); } );

	return {
		key: function ( a ) { return K.input.act( a ); },
		setLeader: function ( on ) { st.leader = !!on; refresh(); },
		addPlayer: function ( name ) { st.players.push( { name: name, tag: "PLY" + ( st.players.length + 1 ), color: DATA.guestColors[ ( st.players.length - 1 ) % 3 ] } ); refresh(); },
		state: function ()
		{
			return { kind: st.kind, focus: rowIds[ list.focus ], roster: rosterFocused ? roster.focus : -1, picker: picker ? picker.o.id : null,
				countdown: countdown.running, players: st.players.length, layers: K.input.layers.length };
		}
	};
} )();
