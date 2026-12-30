// The real lobby behind layout/lobby/live.xml: the only code there that talks
// to the engine (getlobby, getlobbychat, lobby_action:*, docs/spec/lobby.md
// and webcore.md 9.8-9.10). It polls the snapshot, tidies it, and turns
// choices into actions; it knows nothing about how the lobby looks.
// ISC, see LICENSE.
var LobbyModel = ( function ()
{
	function query( request )
	{
		if ( typeof fte_query !== "function" )
			return "";
		try { return fte_query( request ) || ""; } catch ( e ) { return ""; }
	}
	function parse( text )
	{
		try { return JSON.parse( text ); } catch ( e ) { return null; }
	}

	// "" when the engine took it, else its reason
	function act( name )
	{
		var reply = query( "lobby_action:" + name );
		if ( reply === "ok" )
			return "";
		var r = parse( reply );
		return r && r.ok === true ? "" : r && r.error || "That can't be done right now.";
	}

	// UTF-8 as hex keeps typed text out of the console's syntax
	function hex( text )
	{
		var bytes = unescape( encodeURIComponent( text ) ), out = "";
		for ( var i = 0; i < bytes.length; i++ )
			out += ( "0" + bytes.charCodeAt( i ).toString( 16 ) ).slice( -2 );
		return out;
	}

	function find( list, id )
	{
		for ( var i = 0; i < list.length; i++ )
			if ( list[ i ].id === id )
				return list[ i ];
		return null;
	}

	function tidy( d, chat )
	{
		var set = d.settings || {}, hosting = d.hosting && typeof d.hosting === "object" ? d.hosting : null;
		var s = {
			active: !!d.active, host: !!d.isHost, session: d.sessionId || "", phase: String( d.phase || "IDLE" ).toUpperCase(),
			status: d.status || "", error: d.error || "", warning: d.warning || "", network: d.network || "", room: d.roomCode || "",
			seat: d.localSeat == null ? -1 : d.localSeat, max: d.max || 16,
			map: d.map || "", ruleset: set.ruleset || "",
			minutes: Number( set.timelimit ) || 0, frags: Number( set.fraglimit ) || 0,
			canReady: !!d.canReady, canStart: !!d.canStart, canCancel: !!d.canCancel, canChat: !!d.canChat,
			canEdit: !!( d.active && d.isHost && d.canChangeMap ),
			maps: Array.isArray( d.maps ) ? d.maps : [], rulesets: Array.isArray( d.rulesets ) ? d.rulesets : [],
			// the server the lobby starts; null from an engine that only hosts itself
			server: hosting && {
				dedicated: set.servertype === "DEDICATED SERVER", canDedicated: ( hosting.serverTypes || [] ).indexOf( "dedicated" ) !== -1,
				seats: hosting.maxSeats || 16, max: set.maxplayers || d.max || 16, name: set.hostname || "", password: set.passwordText || "",
				listed: !!set[ "public" ],
				bots: set.botsDefault ? "" : set.bots < 0 ? "fill" : String( set.bots || 0 )
			},
			locked: !!set.password, needPassword: !!d.needPassword, target: d.joinTarget || "",
			players: ( Array.isArray( d.players ) ? d.players : [] ).filter( Boolean ),
			chat: chat || [], left: -1
		};
		if ( s.phase === "COUNTDOWN" )
			s.left = Math.max( 0, Math.ceil( ( d.countdownEnd || 0 ) - ( d.serverTime || 0 ) ) );
		s.me = null;
		s.leader = null;
		s.players.forEach( function ( p )
		{
			if ( p.seat === s.seat ) s.me = p;
			if ( p.host ) s.leader = p;
		} );
		var r = find( s.rulesets, s.ruleset ), m = find( s.maps, s.map );
		s.rulesetName = r ? r.name : s.ruleset;
		s.mapName = m ? m.name : s.map;
		s.seatbots = !!( r && r.seatbots );
		return s;
	}

	var model = {
		s: tidy( {}, [] ),
		offline: false,      // no answer from the engine for two seconds
		onchange: null
	};
	var last = "", failing = 0;

	function refresh()
	{
		var d = parse( query( "getlobby" ) );
		if ( !d || typeof d !== "object" )
		{
			failing = failing || Date.now();
			if ( Date.now() - failing >= 2000 && !model.offline )
			{
				model.offline = true;
				if ( model.onchange ) model.onchange();
			}
			return;
		}
		failing = 0;
		var s = tidy( d, d.uiVersion ? parse( query( "getlobbychat" ) ) : [] );
		var key = JSON.stringify( s );
		if ( key === last && !model.offline )
			return;
		last = key;
		model.offline = false;
		model.s = s;
		if ( model.onchange ) model.onchange();
	}

	model.start = function ()
	{
		( function poll() { refresh(); $.Schedule( 0.2, poll ); } )();
	};
	model.query = query;
	model.sound = function ( kind )
	{
		query( "localsound:" + { move: "misc/menu1", accept: "misc/menu2", back: "misc/menu3" }[ kind ] );
	};

	function then( why )
	{
		if ( !why )
			$.Schedule( 0.05, refresh );
		return why;
	}

	// --- what a player can do; each returns "" or why not ---
	model.ready = function ( on ) { return then( act( on ? "ready" : "unready" ) ); };
	model.begin = function () { return then( act( "start" ) ); };
	model.cancel = function () { return then( act( "cancel" ) ); };
	model.setRuleset = function ( id ) { return then( act( "setruleset:" + id ) ); };
	model.setMap = function ( id ) { return then( act( "setmap:" + id ) ); };
	model.setLimits = function ( minutes, frags ) { return then( act( "setlimits:" + minutes + ":" + frags ) ); };
	model.freeSeats = function ( max ) { return Math.max( 0, ( max || model.s.server.max ) - model.s.players.length ); };
	// changes one or more of the server's settings and keeps the others
	model.setServer = function ( change )
	{
		var v = {}, k;
		for ( k in model.s.server ) v[ k ] = model.s.server[ k ];
		for ( k in change ) v[ k ] = change[ k ];
		if ( /["\\;]/.test( v.name + v.password ) )
			return "Names and passwords can't have quotes, backslashes or semicolons.";
		// fewer seats leave less room for bots
		if ( /^\d+$/.test( v.bots ) )
			v.bots = String( Math.min( Number( v.bots ), model.freeSeats( v.max ) ) );
		return then( act( "setserver:" + ( v.dedicated ? "dedicated" : "listen" ) + ":" + v.max + ":" + v.bots + ":" + ( v.listed ? 1 : 0 ) + ":" +
			hex( v.name ) + ":" + hex( v.password ) ) );
	};
	model.say = function ( text )
	{
		var h = hex( text );
		return h.length > 480 ? "That message is too long." : then( act( "chat:" + h ) );
	};
	model.password = function ( text ) { return then( act( "joinpass:" + hex( text ) ) ); };
	model.copyCode = function () { return query( "clipboard_copy:" + model.s.room ) === "ok" ? "" : "The room code couldn't be copied."; };
	model.leave = function ()
	{
		var why = act( "close" );
		if ( !why && query( "cbuf:menu_webcore_title" ).indexOf( "ok" ) === -1 )
			query( "cbuf:menu_webcore" );
		return why;
	};
	model.refresh = refresh;
	return model;
} )();
