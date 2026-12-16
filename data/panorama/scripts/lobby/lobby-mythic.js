// Bulwark lobby template, Halo 3 style: the custom games party lobby
// (docs/spec/ui-lobby-template.md). ISC, see LICENSE.
//
// Behaviour follows Halo 3's pregame_lobby_multiplayer: the left channel
// slides in from x-540 (hold 333 ms, move 333 ms); picking a row slides the
// channel out and a selection screen (pregame_selection) in; right moves to
// the roster, whose focused row grows and shows the service tag; LB / RB on
// your own row starts a team change (legend swaps to Confirm / Cancel), and
// A confirms it after team_change_delay (1000 ms). X opens Prior Game Stats.
var LobbyData = LobbyData || {};
var MythicLobby = ( function ()
{
	var K = LobbyKit, make = K.make, label = K.label;

	var DATA = LobbyData.mythic || {
		lobbies: [ [ "Campaign", "Play the campaign with your party." ], [ "Matchmaking", "Find a match online." ],
			[ "Custom Games", "Set up your own games and rules." ], [ "Forge", "Edit maps with your party." ],
			[ "Theater", "Watch saved films with your party." ] ],
		networks: [ [ "LOCAL", "Play on this console." ], [ "SYSTEM LINK", "Play with consoles on the local network." ],
			[ "XBOX LIVE", "Play with friends online." ] ],
		games: [ [ "SLAYER", "Kill the most enemies." ], [ "CAPTURE THE FLAG", "Bring the enemy flag home." ],
			[ "KING OF THE HILL", "Hold the hill." ], [ "ODDBALL", "Hold the ball." ] ],
		maps: [ [ "ARENA ONE", "A small symmetric arena." ], [ "ARENA TWO", "Open ground with long sightlines." ],
			[ "ARENA THREE", "Tight corridors around a central room." ] ],
		teams: [ [ "red", "#b5544a" ], [ "blue", "#4a6fb5" ], [ "green", "#5aa04a" ], [ "gold", "#b5a03a" ] ],
		players: [ { name: "Player 1", tag: "PLY1", team: 0, local: true }, { name: "Player 2", tag: "P2", team: 0 },
			{ name: "Player 3", tag: "P3", team: 1 }, { name: "Player 4", tag: "P4", team: 1 } ],
		teamChangeDelay: 1000
	};

	var ROWS = [ "switch", "network", "game", "map", "start" ];
	var OFFS = [ 0, 26, 52, 78, 109 ];

	var st = { network: 0, game: 0, map: 0, players: DATA.players.slice(), leader: true, teams: 2 };

	var canvas = $( "#Canvas" ), page = $( "#LobbyPage" );
	K.stage( $( "#Stage" ) );

	// --- channel ----------------------------------------------------------------------------

	var channel = make( "Panel", canvas, "lk-layer lk-slide lk-out" );
	make( "Panel", channel, "my-channel" );
	label( channel, "my-title", "CUSTOM GAMES LOBBY" );
	var rows = [];
	for ( var i = 0; i < ROWS.length; i++ )
	{
		var r = make( "Button", channel, "my-row", { y: 85 + OFFS[ i ], hit: true } );
		label( r, "my-label", "" );
		label( r, "", "" );
		rows.push( r );
	}
	var leaderEl = label( channel, "my-leader lk-hidden", "" );
	var statusEl = label( channel, "my-status lk-wrap", "" );
	label( make( "Panel", channel, "lk-ph my-map" ), "lk-ph-text", "MAP IMAGE" );
	var gtEl = label( make( "Panel", channel, "lk-ph my-gt-icon" ), "lk-ph-text", "" );
	var summaryEl = label( channel, "my-summary", "" );
	var statsEl = make( "Panel", channel, "lk-hints my-stats" );
	K.hints( statsEl, [ [ "X", "Prior Game Stats" ] ] );
	var hintsEl = make( "Panel", channel, "lk-hints my-hints" );

	var rosterBox = make( "Panel", canvas, "lk-layer lk-fade lk-out" );
	var countEl = label( rosterBox, "my-count", "" );
	var slotsEl = make( "Panel", rosterBox, "lk-layer" );
	var teamHint = make( "Panel", rosterBox, "my-team-hint" );
	K.glyph( teamHint, "LB" );
	label( teamHint, "", "Change Teams" );
	K.glyph( teamHint, "RB" );
	var layer2 = make( "Panel", canvas, "lk-layer" );

	function rowText( id )
	{
		switch ( id )
		{
			case "switch": return [ "", "SWITCH LOBBY" ];
			case "network": return [ "NETWORK:", DATA.networks[ st.network ][ 0 ] ];
			case "game": return [ "GAME:", DATA.games[ st.game ][ 0 ] ];
			case "map": return [ "MAP:", DATA.maps[ st.map ][ 0 ] ];
			case "start": return [ "", "START GAME" ];
		}
	}

	var list = K.List( { rows: rows, focus: 4,
		disabled: function ( i ) { return !st.leader && ROWS[ i ] !== "switch"; },
		onConfirm: function ( i ) { openRow( ROWS[ i ] ); } } );

	function refresh()
	{
		for ( var i = 0; i < ROWS.length; i++ )
		{
			var t = rowText( ROWS[ i ] );
			rows[ i ].GetChild( 0 ).text = t[ 0 ];
			rows[ i ].GetChild( 0 ).SetHasClass( "lk-hidden", !t[ 0 ] );
			rows[ i ].GetChild( 1 ).text = t[ 1 ];
			rows[ i ].SetHasClass( "disabled", !st.leader && ROWS[ i ] !== "switch" );
		}
		list.apply();
		leaderEl.SetHasClass( "lk-hidden", st.leader );
		leaderEl.text = st.players[ 0 ].name + " is your Party Leader.";
		if ( !countdown.running )
			statusEl.text = st.leader ? "" : "Waiting for the party leader to start the game.";
		gtEl.text = DATA.games[ st.game ][ 0 ];
		summaryEl.text = cap( DATA.games[ st.game ][ 0 ] ) + " on " + cap( DATA.maps[ st.map ][ 0 ] );
		renderRoster();
		renderHints();
	}
	function cap( s ) { return s.toLowerCase().replace( /\b\w/g, function ( c ) { return c.toUpperCase(); } ); }

	function renderHints()
	{
		K.hints( hintsEl, changing ? [ [ "START", "Settings" ], [ "A", "Confirm" ], [ "B", "Cancel" ] ] :
			[ [ "START", "Settings" ], [ "A", "Select" ], [ "B", "Leave" ] ] );
	}

	// --- roster --------------------------------------------------------------------------------

	var roster = null, changing = null, onRoster = false;

	function renderRoster()
	{
		var keep = roster ? roster.focus : 0;
		slotsEl.RemoveAndDeleteChildren();
		var slots = [];
		for ( var i = 0; i < st.players.length; i++ )
		{
			var p = st.players[ i ];
			var team = changing && changing.slot === i ? changing.team : p.team;
			var s = make( "Button", slotsEl, "my-slot" + ( changing && changing.slot === i ? " changing" : "" ), { y: 64 + 32 * i, hit: true } );
			make( "Panel", s, "my-slot-team", { style: "background-color:" + DATA.teams[ team ][ 1 ] + ";" } );
			label( make( "Panel", s, "lk-ph my-slot-emb" ), "lk-ph-text", "E" );
			label( s, "my-slot-name", p.name );
			label( s, "my-slot-tag", "SERVICE TAG: " + p.tag );
			label( make( "Panel", s, "lk-ph my-slot-lv" ), "lk-ph-text", "LV" );
			label( make( "Panel", s, "lk-ph my-slot-xp" ), "lk-ph-text", "XP" );
			slots.push( s );
		}
		make( "Panel", slotsEl, "my-party-bar", { y: 64, h: 32 * st.players.length - 2 } );
		if ( st.players.length < 16 )
		{
			var y = 64 + 32 * st.players.length;
			make( "Panel", slotsEl, "my-looking-ring", { y: y + 5 } );
			label( slotsEl, "my-looking", "Looking for player...", { y: y + 6 } );
		}
		roster = K.List( { rows: slots, focus: Math.min( keep, slots.length - 1 ), wraps: false,
			onConfirm: function ( i ) { K.hooks.send( "player", { slot: i, name: st.players[ i ].name } ); } } );
		roster.setActive( onRoster );
		countEl.text = st.players.length + " Players in Game";
	}

	// LB / RB on your own row: preview the next / previous team; A confirms
	// after the change delay, B cancels
	function teamStep( d )
	{
		var i = onRoster ? roster.focus : 0;
		var p = st.players[ i ];
		if ( !p || !p.local )
			return;
		if ( !changing )
			changing = { slot: i, team: p.team };
		changing.team = ( changing.team + d + st.teams ) % st.teams;
		if ( !onRoster )
			setRoster( true, i );
		refresh();
	}
	function confirmTeam()
	{
		var c = changing;
		K.input.lock( DATA.teamChangeDelay );
		statusEl.text = "Changing teams...";
		$.Schedule( DATA.teamChangeDelay / 1000, function ()
		{
			st.players[ c.slot ].team = c.team;
			changing = null;
			statusEl.text = "";
			K.hooks.send( "team", { slot: c.slot, team: DATA.teams[ c.team ][ 0 ] } );
			refresh();
		} );
	}

	function setRoster( on, i )
	{
		onRoster = on;
		list.setActive( !on );
		if ( i !== undefined )
			roster.focus = i;
		roster.setActive( on );
	}

	// --- selection screens -------------------------------------------------------------------
	// The lobby channel slides out to x-540 while the selection channel slides
	// in, each on the 666 ms beat; B or a pick reverses it.

	var sel = null;

	function select( id, title, items, cur, set )
	{
		var el = make( "Panel", layer2, "lk-layer lk-slide lk-out" );
		make( "Panel", el, "my-channel" );
		label( el, "my-title", title );
		var help = label( el, "my-select-help lk-wrap", "" );
		var rs = [];
		for ( var i = 0; i < items.length; i++ )
		{
			var r = make( "Button", el, "my-select-row", { y: 85 + 26 * i, hit: true } );
			label( r, "", items[ i ][ 0 ].toUpperCase() );
			rs.push( r );
		}
		var l = K.List( { rows: rs, focus: cur,
			onFocus: function ( i ) { help.text = items[ i ][ 1 ]; },
			onConfirm: function ( i ) { set( i ); K.hooks.send( id, { value: i } ); close(); } } );
		var layer = { modal: true, id: id, on: function ( a )
		{
			if ( a === "up" ) l.move( -1 );
			else if ( a === "down" ) l.move( 1 );
			else if ( a === "accept" ) l.confirm();
			else if ( a === "back" ) close();
			return true;
		} };
		function close()
		{
			sel = null;
			K.input.pop( layer );
			el.AddClass( "lk-out" );
			el.DeleteAsync( 0.7 );
			K.input.lock( K.BEAT );
			channel.RemoveClass( "lk-out" );
			refresh();
		}
		sel = { id: id };
		l.apply();
		channel.AddClass( "lk-out" );
		K.input.push( layer );
		K.input.lock( K.BEAT );
		$.Schedule( 0, function () { el.RemoveClass( "lk-out" ); } );
		K.hooks.send( "selection", { id: id } );
	}

	function openRow( id )
	{
		if ( countdown.running )
			return;
		switch ( id )
		{
			case "switch": return select( "switch_lobby", "SWITCH LOBBY", DATA.lobbies, 2, function ( i ) { K.hooks.send( "switch_lobby", { lobby: DATA.lobbies[ i ][ 0 ] } ); } );
			case "network": return select( "network", "NETWORK", DATA.networks, st.network, function ( i ) { st.network = i; } );
			case "game": return select( "game", "GAME", DATA.games, st.game, function ( i ) { st.game = i; } );
			case "map": return select( "map", "MAP", DATA.maps, st.map, function ( i ) { st.map = i; } );
			case "start":
				countdown.start();
				K.hooks.send( "countdown", { seconds: 5 } );
		}
	}

	var countdown = K.Countdown( 5, function ( n )
	{
		statusEl.text = ( st.leader ? "Press X to cancel the countdown." : "Press X to delay the countdown." ) + "\nThe game starts in " + n + "...";
	}, function ()
	{
		statusEl.text = "";
		K.hooks.send( "start", { game: DATA.games[ st.game ][ 0 ], map: DATA.maps[ st.map ][ 0 ] } );
		K.band( $( "#Stage" ), "STARTING GAME", summaryEl.text + ".", [ [ "B", "Back" ] ] );
	} );

	var lobbyLayer = { id: "lobby", on: function ( a )
	{
		var l = onRoster ? roster : list;
		if ( changing )
		{
			if ( a === "accept" ) confirmTeam();
			else if ( a === "back" ) { changing = null; refresh(); }
			else if ( a === "lb" ) teamStep( -1 );
			else if ( a === "rb" ) teamStep( 1 );
			return true;
		}
		switch ( a )
		{
			case "up": l.move( -1 ); break;
			case "down": l.move( 1 ); break;
			case "right": if ( !onRoster ) setRoster( true ); break;
			case "left": if ( onRoster ) setRoster( false ); break;
			case "accept": l.confirm(); break;
			case "back":
				if ( onRoster ) setRoster( false );
				else if ( countdown.running && st.leader ) { countdown.cancel(); refresh(); }
				else K.hooks.send( "leave", {} );
				break;
			case "x":
				if ( countdown.running )
				{
					if ( st.leader ) { countdown.cancel(); K.hooks.send( "countdown_cancel", {} ); refresh(); }
					else countdown.delay( 3 );
				}
				else
					K.band( $( "#Stage" ), "PRIOR GAME STATS", "A game shows the last game's carnage report here.", [ [ "B", "Back" ] ] );
				break;
			case "lb": teamStep( -1 ); break;
			case "rb": teamStep( 1 ); break;
			case "start": K.band( $( "#Stage" ), "SETTINGS", "A game opens its settings menu here.", [ [ "B", "Back" ] ] ); break;
		}
		return true;
	} };

	refresh();
	K.input.push( lobbyLayer );
	K.input.lock( K.BEAT );
	$.Schedule( 0.05, function () { channel.RemoveClass( "lk-out" ); rosterBox.RemoveClass( "lk-out" ); } );

	return {
		key: function ( a ) { return K.input.act( a ); },
		setLeader: function ( on ) { st.leader = !!on; refresh(); },
		state: function ()
		{
			return { focus: ROWS[ list.focus ], roster: onRoster ? roster.focus : -1, selection: sel ? sel.id : null,
				changing: changing, teams: st.players.map( function ( p ) { return DATA.teams[ p.team ][ 0 ]; } ),
				countdown: countdown.running, layers: K.input.layers.length };
		}
	};
} )();
