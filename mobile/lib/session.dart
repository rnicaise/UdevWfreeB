// Une sortie : connexion au boîtier (la veste en général), flux, enregistrement,
// reconnexion automatique.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:geolocator/geolocator.dart';

import 'arming.dart';
import 'protocol.dart';
import 'recorder.dart';

final ble = FlutterReactiveBle();
final Uuid nusService = Uuid.parse('6e400001-b5a3-f393-e0a9-e50e24dcca9e');
final Uuid nusRx = Uuid.parse('6e400002-b5a3-f393-e0a9-e50e24dcca9e'); // vers le boîtier
final Uuid nusTx = Uuid.parse('6e400003-b5a3-f393-e0a9-e50e24dcca9e'); // depuis le boîtier

const int imuRateHz = 100;

class EventSeen {
  final DateTime at;
  final String text;
  EventSeen(this.at, this.text);
}

class Session extends ChangeNotifier {
  final String deviceId;
  final String name;
  Recorder? rec;

  String state = 'Connexion…';
  bool connected = false;
  bool stopped = false;
  String firmware = '';
  String role = '';
  final SeqTracker vest = SeqTracker();
  final SeqTracker bike = SeqTracker();
  final List<EventSeen> events = [];
  int reconnects = 0;
  Position? lastPos;
  int gpsFixes = 0;
  String gpsError = '';
  List<int>? lastBike; // dernière mesure du vélo (ax ay az mg)
  final Arming arming = Arming();
  bool forceArmed = false; // essai à l'arrêt
  bool? boxArmed; // dernier état confirmé par le boîtier
  int triggers = 0;
  bool get armed => forceArmed || arming.armed;

  StreamSubscription? _connSub, _notifySub, _gpsSub;
  bool _connecting = false;
  Timer? _statusTimer, _uiTimer;
  final LineSplitter _lines = LineSplitter();
  bool _dirty = false;

  Session(this.deviceId, this.name);

  QualifiedCharacteristic _char(Uuid c) =>
      QualifiedCharacteristic(serviceId: nusService, characteristicId: c, deviceId: deviceId);

  Future<void> start() async {
    rec = await Recorder.open(name);
    _uiTimer = Timer.periodic(const Duration(milliseconds: 500), (_) {
      if (_dirty) {
        _dirty = false;
        notifyListeners();
      }
    });
    _startGps();
    _connect();
  }

  void _set(String s) {
    state = s;
    notifyListeners();
  }

  void _connect() {
    if (stopped || _connecting) return;
    _connecting = true;
    _set(reconnects == 0 ? 'Connexion…' : 'Reconnexion…');
    _connSub?.cancel();
    _connSub = ble
        .connectToDevice(
          id: deviceId,
          servicesWithCharacteristicsToDiscover: {nusService: [nusRx, nusTx]},
          connectionTimeout: const Duration(seconds: 10),
        )
        .listen((u) {
      if (u.connectionState == DeviceConnectionState.connected) {
        _connecting = false;
        _setup();
      } else if (u.connectionState == DeviceConnectionState.disconnected) {
        _lost('${u.failure?.message ?? ''}');
      }
    }, onError: (e) => _lost('$e'));
  }

  void _lost(String why) {
    final was = connected;
    connected = false;
    _connecting = false;
    _statusTimer?.cancel();
    _notifySub?.cancel();
    _notifySub = null;
    rec?.note(was ? 'deconnecte $why' : 'connexion ratee $why');
    if (stopped) return;
    if (was) reconnects++;
    _set('Reconnexion…');
    Future.delayed(const Duration(seconds: 2), _connect);
  }

  Future<void> _setup() async {
    if (defaultTargetPlatform == TargetPlatform.android) {
      // 200 trames par seconde : intervalle de connexion court.
      try {
        await ble.requestConnectionPriority(deviceId: deviceId, priority: ConnectionPriority.highPerformance);
      } catch (_) {}
    }
    await _notifySub?.cancel();
    _notifySub = ble.subscribeToCharacteristic(_char(nusTx)).listen(_onBytes, onError: (e) => rec?.note('notif: $e'));
    await Future.delayed(const Duration(milliseconds: 300));
    connected = true;
    vest.restart();
    bike.restart();
    rec?.note('connecte');
    _set('Enregistrement');
    for (final cmd in ['CFG,GET_FW', 'CFG,GET_ROLE', 'IMU,START,$imuRateHz', 'ESB,FLUX,ON', 'ESB,STATUS']) {
      await send(cmd);
    }
    await _sendArming();
    _statusTimer?.cancel();
    _statusTimer = Timer.periodic(const Duration(seconds: 10), (_) async {
      await send('ESB,STATUS');
      await send('REGLES,STATUS');
      // Le boîtier redémarre désarmé : on renvoie l'état s'il diffère.
      if (boxArmed != armed) await _sendArming();
    });
  }

  Future<void> _sendArming() => send('REGLES,ARME,${armed ? 1 : 0}');

  void setForceArmed(bool v) {
    forceArmed = v;
    rec?.note('armement force ${v ? 'oui' : 'non'}');
    _sendArming();
    notifyListeners();
  }

  Future<void> send(String cmd) async {
    if (!connected) return;
    try {
      // Écritures limitées à 20 octets côté boîtier.
      await ble.writeCharacteristicWithoutResponse(_char(nusRx), value: utf8.encode('$cmd\n'));
    } catch (e) {
      rec?.note('envoi rate $cmd: $e');
    }
  }

  void _onBytes(List<int> bytes) {
    final r = rec;
    if (r == null) return;
    for (final line in _lines.add(bytes)) {
      final c = line[0];
      if (c == '#' || c == '%') {
        final s = decodeFrame(line);
        if (s == null) continue;
        if (c == '#') {
          r.sample('veste', vest.push(s.seq), s);
        } else {
          r.sample('velo', bike.push(s.seq), s);
          lastBike = s.v.sublist(0, 3);
        }
      } else {
        r.text('boitier', line);
        if (line.startsWith('FW,')) firmware = line.substring(3).split(',').first;
        if (line.startsWith('ROLE,')) role = line.substring(5);
        if (line.startsWith('ACK,REGLES,ARME,')) boxArmed = line.endsWith('1');
        if (line.startsWith('REGLES,')) {
          final m = RegExp(r'ARME=(\d)').firstMatch(line);
          if (m != null) boxArmed = m.group(1) == '1';
        }
        if (line.startsWith('DECL,')) {
          // DECL,<règle>,ARME|DESARME,<heure boîtier>,<détails>,TIR_BLOQUE
          final p = line.split(',');
          triggers++;
          r.text('evt', line);
          events.insert(0, EventSeen(DateTime.now(),
              'DÉCLENCHEMENT ${p.length > 1 ? p[1] : '?'} — ${p.length > 2 && p[2] == 'ARME' ? 'armé (bips)' : 'désarmé, noté'}'));
          if (events.length > 20) events.removeLast();
        }
        if (line.startsWith('ESB,EVT,')) {
          final p = line.split(',');
          final lat = p.length > 4 ? int.tryParse(p[4]) : null;
          r.text('evt', line);
          events.insert(0, EventSeen(DateTime.now(),
              '${p[2]} n° ${p[3]}${lat != null && lat >= 0 ? ' — ${(lat / 1000).toStringAsFixed(1)} ms' : ''}'));
          if (events.length > 20) events.removeLast();
        }
      }
    }
    _dirty = true;
  }

  Future<void> _startGps() async {
    try {
      if (!await Geolocator.isLocationServiceEnabled()) {
        gpsError = 'localisation coupée';
        return;
      }
      var perm = await Geolocator.checkPermission();
      if (perm == LocationPermission.denied) perm = await Geolocator.requestPermission();
      if (perm == LocationPermission.denied || perm == LocationPermission.deniedForever) {
        gpsError = 'localisation refusée';
        return;
      }
      final LocationSettings settings;
      if (defaultTargetPlatform == TargetPlatform.iOS) {
        settings = AppleSettings(
          accuracy: LocationAccuracy.best,
          activityType: ActivityType.fitness,
          distanceFilter: 0,
          pauseLocationUpdatesAutomatically: false,
          allowBackgroundLocationUpdates: true,
          showBackgroundLocationIndicator: true,
        );
      } else {
        // Service au premier plan : garde l'application active écran éteint.
        settings = AndroidSettings(
          accuracy: LocationAccuracy.best,
          distanceFilter: 0,
          intervalDuration: const Duration(seconds: 1),
          foregroundNotificationConfig: const ForegroundNotificationConfig(
            notificationTitle: 'Enregistrement en cours',
            notificationText: 'Capteurs de la veste et du vélo',
            enableWakeLock: true,
          ),
        );
      }
      _gpsSub = Geolocator.getPositionStream(locationSettings: settings).listen((p) {
        lastPos = p;
        gpsFixes++;
        final kmh = p.speed >= 0 ? p.speed * 3.6 : null;
        if (arming.update((rec?.elapsedMs ?? 0) / 1000.0, kmh)) {
          rec?.note('armement GPS ${arming.armed ? 'ARME' : 'DESARME'} (${kmh?.toStringAsFixed(1)} km/h)');
          _sendArming();
        }
        rec?.text('gps',
            'lat=${p.latitude.toStringAsFixed(6)};lon=${p.longitude.toStringAsFixed(6)};alt=${p.altitude.toStringAsFixed(1)};'
            'v_kmh=${(p.speed * 3.6).toStringAsFixed(1)};precision_m=${p.accuracy.toStringAsFixed(0)}');
        _dirty = true;
      }, onError: (e) {
        gpsError = '$e';
        _dirty = true;
      });
    } catch (e) {
      gpsError = '$e';
    }
  }

  Future<void> stop() async {
    stopped = true;
    _statusTimer?.cancel();
    _uiTimer?.cancel();
    await send('IMU,STOP');
    await send('ESB,FLUX,OFF');
    await Future.delayed(const Duration(milliseconds: 200));
    await _gpsSub?.cancel();
    await _notifySub?.cancel();
    await _connSub?.cancel(); // coupe la connexion
    connected = false;
    await rec?.close();
    state = 'Terminé';
    notifyListeners();
  }
}
