var Config = {
  OWNTONE_BASE: "http://owntone.local:3689",
  MAX_RESULTS: 8
};

// Message key constants (must match appinfo.json)
var MessageKeys = {
  CMD: 0,
  TYPE: 1,
  QUERY: 2,
  URI: 3,
  VOLUME: 4,
  OUTPUT_ID: 5,
  QUEUE_MODE: 6,
  
  RESULT_COUNT: 10,
  RESULT_TITLE_BASE: 20,
  RESULT_URI_BASE: 30,
  
  PLAYER_STATE: 40,
  PLAYER_TRACK: 41,
  PLAYER_ARTIST: 42,
  PLAYER_ALBUM: 43,
  PLAYER_VOLUME: 44,
  PLAYER_SHUFFLE: 45,
  PLAYER_REPEAT: 46,
  
  OUTPUT_COUNT: 50,
  OUTPUT_NAME_BASE: 60,
  OUTPUT_ID_BASE: 70,
  OUTPUT_VOLUME_BASE: 80,
  OUTPUT_ENABLED_BASE: 90,
  
  STATUS: 100,
  
  FAVORITE_COUNT: 110,
  FAVORITE_NAME_BASE: 120,
  FAVORITE_TYPE_BASE: 130,
  
  QUEUE_COUNT: 140,
  QUEUE_SELECTED: 141,
  QUEUE_TITLE_BASE: 150,
  QUEUE_ARTIST_BASE: 160,
  QUEUE_ITEM_ID_BASE: 170,
  
  QUEUE_ITEM_ID: 180,
  PLAYER_AUTO_CLOSE_TIMEOUT: 190,
  APP_AUTO_CLOSE_TIMEOUT: 191,
  VIBRATION: 192,

  RESULT_ARTIST_BASE: 200,

  ARTIST_ALBUM_COUNT: 210,
  ARTIST_ALBUM_NAME_BASE: 220,
  ARTIST_ALBUM_URI_BASE: 240
};

// Command types
var Commands = {
  GET_PLAYER_STATE: 1,
  PLAY_PAUSE: 2,
  NEXT: 3,
  PREVIOUS: 4,
  SET_VOLUME: 5,
  SEARCH: 6,
  RANDOM: 7,
  ADD_TO_QUEUE: 8,
  GET_OUTPUTS: 9,
  SET_OUTPUT_EXCLUSIVE: 10,
  TOGGLE_OUTPUT: 11,
  SET_OUTPUT_VOLUME: 12,
  GET_FAVORITES: 13,
  PLAY: 14,
  PAUSE: 15,
  GET_QUEUE: 16,
  PLAY_QUEUE_ITEM: 17,
  STOP_UPDATES: 18,
  CHECK_UPDATES: 19,
  GET_ARTIST_ALBUMS: 20,
  SET_SHUFFLE: 21,
  SET_REPEAT: 22
};

// OwnTone's repeat modes, in the order of the watch's RepeatMode
var RepeatModes = ['off', 'all', 'single'];

// Content types
var ContentTypes = {
  PLAYLIST: 0,
  ARTIST: 1,
  ALBUM: 2,
  TRACK: 3
};

// How ADD_TO_QUEUE adds an item
var QueueModes = {
  PLAY_NOW: 0,
  PLAY_NEXT: 1,
  PLAY_LAST: 2
};

var ContentTypeNames = ["playlist", "artist", "album", "track"];

// Outgoing messages, sent one at a time and retried on failure. Player state is
// only sent when it changes, so a lost message would leave the watch out of date.
var outbox = [];
var outboxBusy = false;
var SEND_MAX_ATTEMPTS = 3;

// options.kind: replaces a waiting message of the same kind
// options.onFail: called if the message could not be delivered
function sendToPebble(dict, options) {
  options = options || {};
  if (options.kind) {
    outbox = outbox.filter(function(m, i) {
      return (i === 0 && outboxBusy) || m.kind !== options.kind;
    });
  }
  outbox.push({ dict: dict, kind: options.kind, onFail: options.onFail, attempts: 0 });
  sendNext();
}

function sendNext() {
  if (outboxBusy || outbox.length === 0) return;
  outboxBusy = true;
  var message = outbox[0];
  message.attempts++;

  var settled = false;
  function settle(ok) {
    if (settled) return;
    settled = true;
    clearTimeout(watchdog);
    if (ok || message.attempts >= SEND_MAX_ATTEMPTS) {
      outbox.shift();
      outboxBusy = false;
      if (!ok) {
        console.log('Message to watch failed');
        if (message.onFail) message.onFail();
      }
      sendNext();
    } else {
      setTimeout(function() {
        outboxBusy = false;
        sendNext();
      }, 500);
    }
  }
  // In case the phone app never reports a result
  var watchdog = setTimeout(function() { settle(false); }, 15000);

  Pebble.sendAppMessage(message.dict,
    function() { settle(true); },
    function() { settle(false); });
}

function httpGet(url, callback) {
  var xhr = new XMLHttpRequest();
  xhr.timeout = 10000;
  xhr.open('GET', url, true);
  xhr.onreadystatechange = function() {
    if (xhr.readyState === 4) {
      callback(xhr.status, xhr.responseText);
    }
  };
  xhr.send(null);
}

function httpPut(url, callback) {
  var xhr = new XMLHttpRequest();
  xhr.timeout = 10000;
  xhr.open('PUT', url, true);
  xhr.onreadystatechange = function() {
    if (xhr.readyState === 4) {
      callback(xhr.status, xhr.responseText);
    }
  };
  xhr.send(null);
}

function httpPost(url, callback) {
  var xhr = new XMLHttpRequest();
  xhr.timeout = 10000;
  xhr.open('POST', url, true);
  xhr.onreadystatechange = function() {
    if (xhr.readyState === 4) {
      callback(xhr.status, xhr.responseText);
    }
  };
  xhr.send(null);
}

// Player state updates
//
// While the watch is showing player state, listen for change events on OwnTone's
// websocket, and message the watch only when something it displays has changed.
// Polling OwnTone is the fallback when the websocket is not available.
//
// iOS suspends this script while the phone is locked, so neither the websocket
// nor the timers can be relied on. The watch sends CHECK_UPDATES regularly, which
// wakes the script for long enough to look for changes.
var POLL_CONNECTED_MS = 60000;  // websocket open: only guards against a dead socket
var POLL_PLAYING_MS = 5000;
var POLL_IDLE_MS = 15000;
var RECONNECT_MS = 30000;
var EVENT_DEBOUNCE_MS = 200;    // OwnTone sends several events per track change
var VOLUME_SETTLE_MS = 1500;
var REFRESH_STALE_MS = 8000;    // give up on a request lost while suspended

var updatesActive = false;
var socket = null;
var socketOpen = false;
var lastConnectAttempt = 0;
var pollTimer = null;
var eventTimer = null;

var lastState = null;           // last state read from OwnTone
var lastSent = null;            // JSON of the last state sent to the watch
var refreshBusy = false;
var refreshId = 0;
var refreshStarted = 0;
var refreshAgain = false;
var refreshForce = false;

// Output updates run while the watch is on an outputs screen: from GET_OUTPUTS
// until it asks for player state or stops updates.
var outputsActive = false;
var lastOutputsSent = null;     // JSON of the last outputs sent to the watch
var outputHoldUntil = 0;
var outputTimer = null;

var volumeTarget = 0;           // last volume requested from the watch
var volumeHoldUntil = 0;
var volumeTimer = null;
var volumeBusy = false;
var volumePending = false;

var optionChanges = {};         // shuffle and repeat changes from the watch, by message key

function startUpdates() {
  updatesActive = true;
  connectSocket();
  refreshState(true);
  schedulePoll();
}

// The watch woke us up: look for changes missed while suspended.
function checkUpdates() {
  if (!updatesActive) { // the script was restarted
    startUpdates();
    return;
  }
  connectSocket();
  refreshAll();
  schedulePoll();
}

function stopUpdates() {
  updatesActive = false;
  outputsActive = false;
  clearTimeout(pollTimer);
  clearTimeout(eventTimer);
  eventTimer = null;
  closeSocket();
  lastConnectAttempt = 0; // reconnect right away when updates resume
}

function isPlaying(state) {
  return !!state && state[MessageKeys.PLAYER_STATE] === 1;
}

function schedulePoll() {
  clearTimeout(pollTimer);
  if (!updatesActive) return;
  var delay = socketOpen ? POLL_CONNECTED_MS : (isPlaying(lastState) ? POLL_PLAYING_MS : POLL_IDLE_MS);
  pollTimer = setTimeout(function() {
    connectSocket();
    refreshAll();
    schedulePoll();
  }, delay);
}

function closeSocket() {
  var old = socket;
  socket = null;
  socketOpen = false;
  if (old) {
    try { old.close(); } catch (e) {}
  }
}

function connectSocket() {
  if (socket || typeof WebSocket === 'undefined') return;
  var now = Date.now();
  if (now - lastConnectAttempt < RECONNECT_MS) return;
  lastConnectAttempt = now;

  httpGet(Config.OWNTONE_BASE + '/api/config', function(status, response) {
    if (status !== 200 || !updatesActive || socket) return;
    try {
      var port = JSON.parse(response).websocket_port;
      if (!port) return; // websocket disabled on the server
      openSocket(Config.OWNTONE_BASE.replace(/^http/, 'ws').replace(/:\d+$/, '') + ':' + port + '/');
    } catch (e) {
      console.log('Websocket unavailable: ' + e);
    }
  });
}

function openSocket(url) {
  var ws = new WebSocket(url, 'notify');
  socket = ws;
  ws.onopen = function() {
    if (ws !== socket) return;
    console.log('Websocket connected');
    socketOpen = true;
    ws.send(JSON.stringify({ notify: ['player', 'volume', 'queue', 'outputs', 'options'] }));
    refreshAll(); // catch anything missed while connecting
    schedulePoll();
  };
  ws.onmessage = function() {
    if (ws !== socket || eventTimer) return;
    eventTimer = setTimeout(function() {
      eventTimer = null;
      refreshAll();
    }, EVENT_DEBOUNCE_MS);
  };
  ws.onclose = ws.onerror = function() {
    if (ws !== socket) return;
    console.log('Websocket closed, polling instead');
    closeSocket();
    schedulePoll();
  };
}

function refreshAll() {
  refreshState(false);
  if (outputsActive) getOutputs(false);
}

// Read the state from OwnTone and send it to the watch if it changed.
// force: send it even if unchanged, to correct what the watch is showing.
function refreshState(force) {
  if (force) refreshForce = true;
  if (refreshBusy && Date.now() - refreshStarted < REFRESH_STALE_MS) {
    refreshAgain = true;
    return;
  }
  refreshBusy = true;
  refreshStarted = Date.now();
  var id = ++refreshId;
  fetchState(function(state) {
    if (id !== refreshId) return; // replaced by a newer refresh
    refreshBusy = false;
    if (state) {
      var playingChanged = isPlaying(state) !== isPlaying(lastState);
      lastState = state;
      if (playingChanged) schedulePoll(); // the fallback interval depends on it
    }
    // If OwnTone can't be reached, a forced refresh repeats the last known state
    if (lastState && (state || refreshForce)) sendState(lastState, refreshForce);
    refreshForce = false;
    if (refreshAgain) {
      refreshAgain = false;
      refreshState(false);
    }
  });
}

// Settings the watch is changing right now, by message key. It already shows
// these values, which OwnTone may not report yet.
function heldValues() {
  var now = Date.now();
  var held = {};
  if (now < volumeHoldUntil) held[MessageKeys.PLAYER_VOLUME] = volumeTarget;
  for (var key in optionChanges) {
    if (now < optionChanges[key].holdUntil) held[key] = optionChanges[key].value;
  }
  return held;
}

function withValues(state, values) {
  var copy = JSON.parse(JSON.stringify(state));
  for (var key in values) copy[key] = values[key];
  return copy;
}

function sendState(state, force) {
  var held = heldValues();
  state = withValues(state, held);
  // Wait for the change to settle if nothing else is different
  if (!force && lastSent && JSON.stringify(state) === JSON.stringify(withValues(JSON.parse(lastSent), held))) return;
  var json = JSON.stringify(state);
  if (!force && json === lastSent) return;
  lastSent = json;
  sendToPebble(state, {
    kind: 'state',
    onFail: function() { lastSent = null; } // send again at the next refresh
  });
}

function fetchState(callback) {
  httpGet(Config.OWNTONE_BASE + '/api/player', function(status, response) {
    var state = null;
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        state = {};
        state[MessageKeys.PLAYER_STATE] = data.state === 'play' ? 1 : (data.state === 'pause' ? 2 : 0);
        state[MessageKeys.PLAYER_VOLUME] = typeof data.volume === 'number' ? data.volume : 50;
        state[MessageKeys.PLAYER_SHUFFLE] = data.shuffle ? 1 : 0;
        state[MessageKeys.PLAYER_REPEAT] = Math.max(0, RepeatModes.indexOf(data.repeat));
      } catch (e) {
        state = null;
        console.log('Error parsing player state: ' + e);
      }
    }
    if (!state) {
      callback(null);
      return;
    }
    getCurrentTrack(function(trackDict) {
      for (var key in trackDict) {
        state[key] = trackDict[key];
      }
      callback(state);
    });
  });
}

// Follow up on a playback command. The delay lets OwnTone act on it first.
function afterCommand(name, status, delay, force) {
  if (status === 200 || status === 204) {
    setTimeout(function() { refreshState(force); }, delay);
  } else {
    // The watch already shows the expected result, so correct it
    console.log(name + ' failed: ' + status);
    refreshState(true);
  }
}

function getCurrentTrack(callback) {
  httpGet(Config.OWNTONE_BASE + '/api/queue?id=now_playing', function(status, response) {
    var dict = {};
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        if (data.items && data.items.length > 0) {
          var track = data.items[0];
          var isStream = track.data_kind === 'url';

          if (isStream) {
            // OwnTone maps radio streams as station name in title and the current song in album.
            dict[MessageKeys.PLAYER_TRACK] = track.album || track.title || 'Unknown';
            dict[MessageKeys.PLAYER_ALBUM] = track.title || track.album || 'Unknown';
          } else {
            dict[MessageKeys.PLAYER_TRACK] = track.title || 'Unknown';
            dict[MessageKeys.PLAYER_ALBUM] = track.album || 'Unknown';
          }

          dict[MessageKeys.PLAYER_ARTIST] = track.artist || 'Unknown';
        } else {
          dict[MessageKeys.PLAYER_TRACK] = 'No track';
          dict[MessageKeys.PLAYER_ARTIST] = '';
          dict[MessageKeys.PLAYER_ALBUM] = '';
        }
      } catch (e) {
        console.log('Error parsing current track: ' + e);
        dict[MessageKeys.PLAYER_TRACK] = 'Error';
        dict[MessageKeys.PLAYER_ARTIST] = '';
        dict[MessageKeys.PLAYER_ALBUM] = '';
      }
    } else {
      dict[MessageKeys.PLAYER_TRACK] = 'No track';
      dict[MessageKeys.PLAYER_ARTIST] = '';
      dict[MessageKeys.PLAYER_ALBUM] = '';
    }
    callback(dict);
  });
}

function play() {
  httpPut(Config.OWNTONE_BASE + '/api/player/play', function(status) {
    afterCommand('Play', status, 200, false);
  });
}

function pause() {
  httpPut(Config.OWNTONE_BASE + '/api/player/pause', function(status) {
    afterCommand('Pause', status, 200, true);
  });
}

function playPause() {
  httpPut(Config.OWNTONE_BASE + '/api/player/toggle', function(status) {
    afterCommand('Play/Pause', status, 200, true);
  });
}

function next() {
  httpPut(Config.OWNTONE_BASE + '/api/player/next', function(status) {
    afterCommand('Next', status, 500, false);
  });
}

function previous() {
  httpPut(Config.OWNTONE_BASE + '/api/player/previous', function(status) {
    afterCommand('Previous', status, 500, false);
  });
}

// One request at a time, always ending on the latest value.
function setVolume(volume) {
  volumeTarget = volume;
  volumeHoldUntil = Date.now() + VOLUME_SETTLE_MS;
  clearTimeout(volumeTimer);
  volumeTimer = setTimeout(function() { refreshState(false); }, VOLUME_SETTLE_MS + 100);
  volumePending = true;
  sendVolume();
}

function sendVolume() {
  if (volumeBusy || !volumePending) return;
  volumeBusy = true;
  volumePending = false;
  httpPut(Config.OWNTONE_BASE + '/api/player/volume?volume=' + volumeTarget, function(status) {
    volumeBusy = false;
    if (status !== 200 && status !== 204) {
      console.log('Set volume failed: ' + status);
      volumeHoldUntil = 0;
      refreshState(true);
    }
    sendVolume();
  });
}

var TRACK_SEARCH_LIMIT = 100;

// Sort by how well the title matches: exact, then starting with the query, then
// the rest. Items that match equally well keep their order.
function closestTitles(items, query) {
  var pattern = query.replace(/_/g, '.');
  var exact = new RegExp('^' + pattern + '$', 'i');
  var prefix = new RegExp('^' + pattern + '\\b', 'i');
  var groups = [[], [], []];
  items.forEach(function(item) {
    var title = item.title || '';
    groups[exact.test(title) ? 0 : (prefix.test(title) ? 1 : 2)].push(item);
  });
  return groups[0].concat(groups[1], groups[2]);
}

// Shorten text to a number of UTF-8 bytes, so a full page of results fits the
// watch's message buffer.
function clip(text, maxBytes) {
  text = String(text);
  while (unescape(encodeURIComponent(text)).length > maxBytes) {
    text = text.slice(0, -1).replace(/[\uD800-\uDBFF]$/, '');
  }
  return text;
}

// Change shuffle or repeat. One request at a time, always ending on the latest value.
function setOption(key, name, value, toParam) {
  var change = optionChanges[key] || (optionChanges[key] = {});
  change.value = value;
  change.holdUntil = Date.now() + VOLUME_SETTLE_MS;
  clearTimeout(change.timer);
  change.timer = setTimeout(function() { refreshState(false); }, VOLUME_SETTLE_MS + 100);
  change.pending = true;

  function send() {
    if (change.busy || !change.pending) return;
    change.busy = true;
    change.pending = false;
    httpPut(Config.OWNTONE_BASE + '/api/player/' + name + '?state=' + toParam(change.value), function(status) {
      change.busy = false;
      if (status !== 200 && status !== 204) {
        console.log('Set ' + name + ' failed: ' + status);
        if (!change.pending) {
          change.holdUntil = 0;
          refreshState(true);
        }
      }
      send();
    });
  }
  send();
}

function setShuffle(value) {
  setOption(MessageKeys.PLAYER_SHUFFLE, 'shuffle', value ? 1 : 0, function(v) { return v ? 'true' : 'false'; });
}

function setRepeat(value) {
  setOption(MessageKeys.PLAYER_REPEAT, 'repeat', value, function(v) { return RepeatModes[v] || 'off'; });
}

function search(type, query) {
  // Sanitize query: remove common punctuation and collapse whitespace so
  // server receives clean terms (helps dictation results).
  if (typeof query === 'string') {
    // OwnTone matches with SQL LIKE, where _ stands for any one character. Use it
    // for apostrophes inside words and accented letters, so "Don't" still matches.
    query = query.replace(/(\w)['\u2019](?=\w)/g, '$1_').replace(/[\u00C0-\u024F]/g, '_');
    // Remove characters that are not word chars or whitespace
    query = query.replace(/[^\w\s]/g, ' ');
    // Collapse multiple spaces and trim
    query = query.replace(/\s+/g, ' ').trim();
  }

  var typeName = ContentTypeNames[type] || 'playlist';
  var url = Config.OWNTONE_BASE + '/api/search?type=' + encodeURIComponent(typeName) + 
            '&query=' + encodeURIComponent(query);
  if (type === ContentTypes.TRACK) {
    // Many titles can share a word and OwnTone sorts them by name, so get more
    // than fit on the watch and pick the closest.
    url += '&media_kind=music&limit=' + TRACK_SEARCH_LIMIT;
  } else {
    url += '&limit=' + Config.MAX_RESULTS;
  }
  
  httpGet(url, function(status, response) {
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        var items = [];
        
        // Extract items based on type
        if (data.playlists && data.playlists.items) {
          items = data.playlists.items;
        } else if (data.artists && data.artists.items) {
          items = data.artists.items;
        } else if (data.albums && data.albums.items) {
          items = data.albums.items;
        } else if (data.tracks && data.tracks.items) {
          items = closestTitles(data.tracks.items, query).slice(0, Config.MAX_RESULTS);
        }
        
        sendResults(items);
      } catch (e) {
        console.log('Error parsing search results: ' + e);
        sendResults([]);
      }
    } else {
      sendResults([]);
    }
  });
}

function random(type) {
  var typeName = ContentTypeNames[type] || 'playlist';
  var url;
  
  if (typeName === 'playlist') {
    var letters = 'abcdefghijklmnopqrstuvwxyz';
    var randomLetter = letters[Math.floor(Math.random() * letters.length)];
    var randomOffset = Math.floor(Math.random() * 20);
    url = Config.OWNTONE_BASE + '/api/search?type=playlist&query=' + randomLetter + 
          '&limit=' + Config.MAX_RESULTS + '&offset=' + randomOffset;
  } else {
    url = Config.OWNTONE_BASE + '/api/search?type=' + encodeURIComponent(typeName) + 
          '&expression=' + encodeURIComponent('media_kind is music order by random desc') + 
          '&limit=' + Config.MAX_RESULTS;
  }
  
  httpGet(url, function(status, response) {
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        var items = [];
        
        if (data.playlists && data.playlists.items) {
          items = data.playlists.items;
        } else if (data.artists && data.artists.items) {
          items = data.artists.items;
        } else if (data.albums && data.albums.items) {
          items = data.albums.items;
        }
        
        sendResults(items);
      } catch (e) {
        console.log('Error parsing random results: ' + e);
        sendResults([]);
      }
    } else {
      sendResults([]);
    }
  });
}

function sendResults(items) {
  var dict = {};
  dict[MessageKeys.RESULT_COUNT] = items.length;
  
  for (var i = 0; i < items.length && i < Config.MAX_RESULTS; i++) {
    var title = items[i].name || items[i].title || 'Unknown';
    var uri = items[i].uri || items[i].path || '';
    
    dict[MessageKeys.RESULT_TITLE_BASE + i] = clip(title, 63);
    if (items[i].artist) { // tracks and albums
      dict[MessageKeys.RESULT_ARTIST_BASE + i] = clip(items[i].artist, 47);
    }
    dict[MessageKeys.RESULT_URI_BASE + i] = uri;
  }
  
  sendToPebble(dict);
}

// Send an artist's albums. max: how many the watch can show.
function getArtistAlbums(artistUri, max) {
  function reply(albums) {
    var dict = {};
    dict[MessageKeys.URI] = artistUri;
    dict[MessageKeys.ARTIST_ALBUM_COUNT] = albums.length;
    albums.forEach(function(album, i) {
      dict[MessageKeys.ARTIST_ALBUM_NAME_BASE + i] = clip(album.name || 'Unknown', 40);
      dict[MessageKeys.ARTIST_ALBUM_URI_BASE + i] = album.uri;
    });
    sendToPebble(dict, { kind: 'artist-albums' });
  }

  var match = /^library:artist:(\d+)$/.exec(artistUri);
  if (!match) {
    reply([]);
    return;
  }
  httpGet(Config.OWNTONE_BASE + '/api/library/artists/' + match[1] + '/albums?limit=' + max, function(status, response) {
    var albums = [];
    try {
      if (status === 200) albums = JSON.parse(response).items || [];
    } catch (e) {
      console.log('Error parsing albums: ' + e);
    }
    reply(albums.slice(0, max));
  });
}

function addToQueue(uri, type, mode) {
  if (mode === QueueModes.PLAY_NEXT || mode === QueueModes.PLAY_LAST || type === ContentTypes.TRACK) {
    insertInQueue(uri, mode);
    return;
  }
  var shuffle = 'true';
  if (type === ContentTypes.ALBUM) shuffle = 'false';
  
  var url = Config.OWNTONE_BASE + '/api/queue/items/add?uris=' + encodeURIComponent(uri) + 
            '&clear=true&playback=start&shuffle=' + shuffle;
  
  httpPost(url, function(status, response) {
    afterCommand('Add to queue', status, 500, false);
  });
}

// Add to the queue without replacing it. PLAY_NOW goes in after the current item
// and skips to it.
function insertInQueue(uri, mode) {
  httpGet(Config.OWNTONE_BASE + '/api/queue?id=now_playing', function(status, response) {
    var data;
    try {
      data = JSON.parse(response);
    } catch (e) {
      data = null;
    }
    if (status !== 200 || !data) {
      afterCommand('Add to queue', status === 200 ? 0 : status, 0, false);
      return;
    }
    var current = data.items && data.items[0]; // none when stopped
    var position = current ? current.position + 1 : 0;
    // Always give a position: with shuffle on, OwnTone reshuffles everything
    // after the current item when a plain add puts something at the end.
    if (mode === QueueModes.PLAY_LAST) position = data.count || 0;

    var url = Config.OWNTONE_BASE + '/api/queue/items/add?uris=' + encodeURIComponent(uri) +
              '&position=' + position;
    if (mode !== QueueModes.PLAY_NEXT && mode !== QueueModes.PLAY_LAST) {
      url += '&playback=start&playback_from_position=' + position;
    }
    httpPost(url, function(status) {
      afterCommand('Add to queue', status, 500, false);
    });
  });
}

// force: send the outputs even if unchanged.
function getOutputs(force) {
  httpGet(Config.OWNTONE_BASE + '/api/outputs', function(status, response) {
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        var outputs = data.outputs || [];
        
        var dict = {};
        dict[MessageKeys.OUTPUT_COUNT] = Math.min(outputs.length, Config.MAX_RESULTS);
        
        for (var i = 0; i < outputs.length && i < Config.MAX_RESULTS; i++) {
          dict[MessageKeys.OUTPUT_NAME_BASE + i] = outputs[i].name || 'Unknown';
          dict[MessageKeys.OUTPUT_ID_BASE + i] = String(outputs[i].id || '0');
          dict[MessageKeys.OUTPUT_VOLUME_BASE + i] = outputs[i].volume || 0;
          dict[MessageKeys.OUTPUT_ENABLED_BASE + i] = outputs[i].selected ? 1 : 0;
        }
        
        var json = JSON.stringify(dict);
        // Unforced updates wait while the watch is changing an output's volume
        if (!force && (json === lastOutputsSent || Date.now() < outputHoldUntil)) return;
        lastOutputsSent = json;
        sendToPebble(dict, {
          kind: 'outputs',
          onFail: function() { lastOutputsSent = null; }
        });
      } catch (e) {
        console.log('Error parsing outputs: ' + e);
      }
    }
  });
}

function setOutputExclusive(outputId) {
  // Use the /api/outputs/set endpoint to enable only the selected output
  console.log('OwnTone Remote: Setting exclusive output: ' + outputId);
  var data = JSON.stringify({ outputs: [outputId] });
  var xhr = new XMLHttpRequest();
  xhr.open('PUT', Config.OWNTONE_BASE + '/api/outputs/set', true);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.onload = function() {
    console.log('OwnTone Remote: Set exclusive output response: ' + xhr.status);
    // Refresh outputs list after switching
    setTimeout(function() { getOutputs(true); }, 500);
  };
  xhr.onerror = function() {
    console.log('OwnTone Remote: Error setting exclusive output');
  };
  
  try {
    xhr.send(data);
  } catch (e) {
    console.log('OwnTone Remote: Error setting exclusive output: ' + e);
  }
}

function toggleOutput(outputId) {
  console.log('OwnTone Remote: Toggling output ' + outputId);
  httpGet(Config.OWNTONE_BASE + '/api/outputs/' + outputId, function(status, response) {
    console.log('OwnTone Remote: Get output status: ' + status);
    if (status === 200) {
      try {
        var data = JSON.parse(response);
        var newState = !data.selected;
        console.log('OwnTone Remote: Setting output selected=' + newState);
        
        // Use proper JSON body for PUT request
        var updateData = JSON.stringify({ selected: newState });
        var xhr = new XMLHttpRequest();
        xhr.open('PUT', Config.OWNTONE_BASE + '/api/outputs/' + outputId, true);
        xhr.setRequestHeader('Content-Type', 'application/json');
        xhr.onload = function() {
          console.log('OwnTone Remote: Toggle output response: ' + xhr.status);
          getOutputs(true);
        };
        xhr.send(updateData);
      } catch (e) {
        console.log('OwnTone Remote: Error toggling output: ' + e);
      }
    }
  });
}

function setOutputVolume(outputId, volume) {
  console.log('OwnTone Remote: Setting output ' + outputId + ' volume to ' + volume);
  outputHoldUntil = Date.now() + VOLUME_SETTLE_MS;
  lastOutputsSent = null; // always confirm the result to the watch afterwards
  clearTimeout(outputTimer);
  outputTimer = setTimeout(function() {
    if (outputsActive) getOutputs(false);
  }, VOLUME_SETTLE_MS + 100);
  var data = JSON.stringify({ volume: volume });
  var xhr = new XMLHttpRequest();
  xhr.open('PUT', Config.OWNTONE_BASE + '/api/outputs/' + outputId, true);
  xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.onload = function() {
    console.log('OwnTone Remote: Set output volume response: ' + xhr.status);
  };
  xhr.send(data);
}

function getFavorites() {
  var stored = localStorage.getItem('owntone_favorites');
  var favorites = { playlists: [], artists: [], albums: [] };
  
  if (stored) {
    try {
      favorites = JSON.parse(stored);
    } catch (e) {
      console.log('Error loading favorites: ' + e);
    }
  }
  
  sendFavorites(favorites);
}

function sendFavorites(favorites) {
  // Flatten favorites into a single array with type info
  // Support up to 10 of each type (30 total)
  var allFavorites = [];
  
  // Add playlists (type 0) - up to 10
  for (var i = 0; i < favorites.playlists.length && i < 10; i++) {
    allFavorites.push({ name: favorites.playlists[i], type: ContentTypes.PLAYLIST });
  }
  
  // Add artists (type 1) - up to 10
  for (var i = 0; i < favorites.artists.length && i < 10; i++) {
    allFavorites.push({ name: favorites.artists[i], type: ContentTypes.ARTIST });
  }
  
  // Add albums (type 2) - up to 10
  for (var i = 0; i < favorites.albums.length && i < 10; i++) {
    allFavorites.push({ name: favorites.albums[i], type: ContentTypes.ALBUM });
  }
  
  var dict = {};
  dict[MessageKeys.FAVORITE_COUNT] = allFavorites.length;
  
  for (var i = 0; i < allFavorites.length && i < 30; i++) {
    // Compute keys to match appinfo.json layout (three groups: 0-9, 10-19, 20-29)
    var nameKey, typeKey;
    if (i < 10) {
      nameKey = MessageKeys.FAVORITE_NAME_BASE + i;               // 120..129
      typeKey = MessageKeys.FAVORITE_TYPE_BASE + i;               // 130..139
    } else if (i < 20) {
      nameKey = MessageKeys.FAVORITE_NAME_BASE + 20 + (i - 10);   // 140..149
      typeKey = MessageKeys.FAVORITE_TYPE_BASE + 30 + (i - 10);   // 160..169
    } else {
      nameKey = MessageKeys.FAVORITE_NAME_BASE + 30 + (i - 20);   // 150..159
      typeKey = MessageKeys.FAVORITE_TYPE_BASE + 40 + (i - 20);   // 170..179
    }

    // Debug: log keys and values to help diagnose any key/collision issues
    // Send both name and type as strings to ensure consistent encoding across the bridge
    dict[nameKey] = String(allFavorites[i].name);
    dict[typeKey] = String(allFavorites[i].type);
  }
  
  console.log('Sending ' + allFavorites.length + ' favorites to watch');
  sendToPebble(dict);
}

function getQueue() {
  // First get player state to find current item
  var playerXhr = new XMLHttpRequest();
  playerXhr.open('GET', Config.OWNTONE_BASE + '/api/player', true);
  playerXhr.onload = function() {
    if (playerXhr.readyState === 4 && playerXhr.status === 200) {
      var playerData = JSON.parse(playerXhr.responseText);
      var currentItemId = playerData.item_id || 0;
      
      // Now get queue
      var queueXhr = new XMLHttpRequest();
      queueXhr.open('GET', Config.OWNTONE_BASE + '/api/queue', true);
      queueXhr.onload = function() {
        if (queueXhr.readyState === 4 && queueXhr.status === 200) {
          var response = JSON.parse(queueXhr.responseText);
          sendQueue(response.items || [], currentItemId);
        } else {
          console.log('Queue request failed: ' + queueXhr.status);
        }
      };
      queueXhr.send(null);
    } else {
      console.log('Player request failed: ' + playerXhr.status);
    }
  };
  playerXhr.send(null);
}

function sendQueue(items, currentItemId) {
  // Find position of currently playing item
  var currentPos = -1;
  for (var i = 0; i < items.length; i++) {
    if (items[i].id === currentItemId) {
      currentPos = i;
      break;
    }
  }
  
  // If not found, start from the beginning
  if (currentPos === -1) {
    currentPos = 0;
  }
  
  // Show up to 4 before current, current, up to 5 after (10 total)
  var startPos = Math.max(0, currentPos - 4);
  var endPos = Math.min(items.length, startPos + 10);

  // Adjust start if we're near the end
  if (endPos - startPos < 10) {
    startPos = Math.max(0, endPos - 10);
  }
  
  var slicedItems = items.slice(startPos, endPos);
  var selectedIndex = currentPos - startPos;
  
  var count = slicedItems.length;
  var dict = {};
  dict[MessageKeys.QUEUE_COUNT] = count;
  dict[MessageKeys.QUEUE_SELECTED] = selectedIndex;
  
  for (var i = 0; i < count; i++) {
    var item = slicedItems[i];
    dict[MessageKeys.QUEUE_TITLE_BASE + i] = item.title || 'Unknown';
    dict[MessageKeys.QUEUE_ARTIST_BASE + i] = item.artist || '';
    dict[MessageKeys.QUEUE_ITEM_ID_BASE + i] = item.id;
  }
  
  console.log('Sending ' + count + ' queue items (selected: ' + selectedIndex + ') to watch');
  sendToPebble(dict);
}

function playQueueItem(itemId) {
  var xhr = new XMLHttpRequest();
  xhr.open('PUT', Config.OWNTONE_BASE + '/api/player/play?item_id=' + itemId, true);
  xhr.onload = function() {
    if (xhr.readyState === 4) {
      afterCommand('Play queue item', xhr.status, 500, true);
    }
  };
  xhr.send(null);
}

function storedInt(key, defaultValue) {
  var value = parseInt(localStorage.getItem(key), 10);
  return isNaN(value) ? defaultValue : value;
}

// Send all watch settings in one message. Defaults match config.html.
function sendSettings() {
  var dict = {};
  dict[MessageKeys.PLAYER_AUTO_CLOSE_TIMEOUT] = storedInt('owntone_player_auto_close_timeout', 30);
  dict[MessageKeys.APP_AUTO_CLOSE_TIMEOUT] = storedInt('owntone_app_auto_close_timeout', 300);
  dict[MessageKeys.VIBRATION] = storedInt('owntone_vibration', 1);
  sendToPebble(dict, { kind: 'settings' });
}

// Pebble event handlers
Pebble.addEventListener('ready', function(e) {
  console.log('OwnTone Remote JS ready, server: ' + Config.OWNTONE_BASE);
  // The app always opens on the player, and its first request may have been
  // sent before this script was running.
  startUpdates();
  sendSettings();
});

Pebble.addEventListener('appmessage', function(e) {
  var payload = e.payload;
  
  if (!payload) {
    return;
  }
  
  // PebbleKit JS converts numeric keys to their string names from appinfo.json.
  // Compare with undefined: 0 is a valid volume and content type.
  function arg(name) {
    return payload[name] !== undefined ? payload[name] : payload[MessageKeys[name]];
  }
  var cmd = arg('CMD');
  
  switch (cmd) {
    case Commands.GET_PLAYER_STATE:
      outputsActive = false;
      startUpdates();
      break;
      
    case Commands.CHECK_UPDATES:
      checkUpdates();
      break;

    case Commands.STOP_UPDATES:
      stopUpdates();
      break;
      
    case Commands.PLAY_PAUSE:
      playPause();
      break;
      
    case Commands.PLAY:
      play();
      break;
      
    case Commands.PAUSE:
      pause();
      break;
      
    case Commands.NEXT:
      next();
      break;
      
    case Commands.PREVIOUS:
      previous();
      break;
      
    case Commands.SET_VOLUME:
      setVolume(arg('VOLUME'));
      break;
      
    case Commands.SEARCH:
      search(arg('TYPE'), arg('QUERY'));
      break;
      
    case Commands.RANDOM:
      random(arg('TYPE'));
      break;
      
    case Commands.ADD_TO_QUEUE:
      addToQueue(arg('URI'), arg('TYPE'), arg('QUEUE_MODE'));
      break;
      
    case Commands.SET_SHUFFLE:
      setShuffle(arg('PLAYER_SHUFFLE'));
      break;

    case Commands.SET_REPEAT:
      setRepeat(arg('PLAYER_REPEAT'));
      break;

    case Commands.GET_ARTIST_ALBUMS:
      getArtistAlbums(arg('URI'), arg('RESULT_COUNT'));
      break;

    case Commands.GET_OUTPUTS:
      outputsActive = true;
      getOutputs(true);
      break;
      
    case Commands.SET_OUTPUT_EXCLUSIVE:
      setOutputExclusive(arg('OUTPUT_ID'));
      break;
      
    case Commands.TOGGLE_OUTPUT:
      toggleOutput(arg('OUTPUT_ID'));
      break;
      
    case Commands.SET_OUTPUT_VOLUME:
      setOutputVolume(arg('OUTPUT_ID'), arg('VOLUME'));
      break;
      
    case Commands.GET_FAVORITES:
      getFavorites();
      break;
      
    case Commands.GET_QUEUE:
      getQueue();
      break;
      
    case Commands.PLAY_QUEUE_ITEM:
      playQueueItem(arg('QUEUE_ITEM_ID'));
      break;
  }
});

Pebble.addEventListener('showConfiguration', function(e) {
  // Build current settings from PebbleKit JS localStorage and pass to the
  // configuration page so it can pre-populate fields.
  try {
    var cfg = {};

    var favs = localStorage.getItem('owntone_favorites');
    if (favs) {
      try { cfg.favorites = JSON.parse(favs); } catch (e) { cfg.favorites = null; }
    }

    var ptimeout = localStorage.getItem('owntone_player_auto_close_timeout');
    if (ptimeout !== null) cfg.playerAutoCloseTimeout = parseInt(ptimeout);

    var atimeout = localStorage.getItem('owntone_app_auto_close_timeout');
    if (atimeout !== null) cfg.appAutoCloseTimeout = parseInt(atimeout);

    // Include vibration setting so the config page pre-populates correctly
    var vib = localStorage.getItem('owntone_vibration');
    if (vib !== null) cfg.vibration = parseInt(vib);

    var url = 'https://cdlenfert.github.io/pebble-owntone-remote/config.html';
    url += '?settings=' + encodeURIComponent(JSON.stringify(cfg || {}));
    Pebble.openURL(url);
  } catch (err) {
    // Fallback to opening without settings if anything goes wrong
    Pebble.openURL('https://cdlenfert.github.io/pebble-owntone-remote/config.html');
  }
});

Pebble.addEventListener('webviewclosed', function(e) {
  if (e && e.response) {
    try {
      var settings = JSON.parse(decodeURIComponent(e.response));
      console.log('Configuration received:', settings);
      
      if (settings.favorites) {
        localStorage.setItem('owntone_favorites', JSON.stringify(settings.favorites));
        sendFavorites(settings.favorites);
      }
      
      if (settings.playerAutoCloseTimeout !== undefined) {
        localStorage.setItem('owntone_player_auto_close_timeout', String(settings.playerAutoCloseTimeout));
      }
      if (settings.appAutoCloseTimeout !== undefined) {
        localStorage.setItem('owntone_app_auto_close_timeout', String(settings.appAutoCloseTimeout));
      }
      if (settings.vibration !== undefined) {
        localStorage.setItem('owntone_vibration', String(settings.vibration));
      }
      sendSettings();
    } catch (err) {
      console.log('Error parsing config response: ' + err);
    }
  }
});
