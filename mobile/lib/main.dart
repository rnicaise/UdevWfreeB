import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:share_plus/share_plus.dart';

import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';

import 'recorder.dart';
import 'protocol.dart';
import 'protocol_v01.dart';
import 'session.dart';

void main() => runApp(const App());

class App extends StatelessWidget {
  const App({super.key});

  @override
  Widget build(BuildContext context) => MaterialApp(
        title: 'Acquisition vélo',
        theme: ThemeData(colorSchemeSeed: Colors.blue, brightness: Brightness.dark, useMaterial3: true),
        home: const RootPage(),
      );
}

// ------------------------------------------------------------ deux onglets

class RootPage extends StatelessWidget {
  const RootPage({super.key});

  @override
  Widget build(BuildContext context) => DefaultTabController(
        length: 2,
        child: Scaffold(
          appBar: AppBar(
            title: const Text('Acquisition vélo'),
            bottom: const TabBar(tabs: [
              Tab(icon: Icon(Icons.fiber_manual_record), text: 'Sorties'),
              Tab(icon: Icon(Icons.rule), text: 'Protocole $protocolVersion'),
            ]),
          ),
          body: const TabBarView(children: [HomePage(), ProtocolPage()]),
        ),
      );
}

class ProtocolPage extends StatelessWidget {
  const ProtocolPage({super.key});

  @override
  Widget build(BuildContext context) => ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Text('Protocole de déclenchement $protocolVersion', style: Theme.of(context).textTheme.titleLarge),
          const SizedBox(height: 4),
          const Text('Appliqué par le firmware 311 et plus (veste et vélo).', style: TextStyle(color: Colors.white60)),
          for (final s in protocolV01) ...[
            const SizedBox(height: 18),
            Text(s.title, style: Theme.of(context).textTheme.titleMedium),
            const SizedBox(height: 6),
            for (final l in s.lines)
              Padding(padding: const EdgeInsets.only(bottom: 6), child: Text(l)),
          ],
        ],
      );
}

// ------------------------------------------------------------------ accueil

class HomePage extends StatefulWidget {
  const HomePage({super.key});
  @override
  State<HomePage> createState() => _HomePageState();
}

class _HomePageState extends State<HomePage> {
  final Map<String, DiscoveredDevice> _found = {};
  StreamSubscription? _scanSub;
  bool _scanning = false;
  String _error = '';
  List<File> _files = [];

  @override
  void initState() {
    super.initState();
    _loadFiles();
  }

  Future<void> _loadFiles() async {
    final dir = await Recorder.folder();
    final files = dir.listSync().whereType<File>().where((f) => f.path.endsWith('.csv')).toList()
      ..sort((a, b) => b.path.compareTo(a.path));
    if (mounted) setState(() => _files = files);
  }

  Future<void> _scan() async {
    setState(() {
      _found.clear();
      _error = '';
      _scanning = true;
    });
    await _scanSub?.cancel();
    _scanSub = ble.scanForDevices(withServices: [], scanMode: ScanMode.lowLatency).listen((d) {
      if (d.name.isEmpty) return;
      _found[d.id] = d;
      if (mounted) setState(() {});
    }, onError: (e) {
      if (mounted) setState(() => _error = 'Bluetooth indisponible : $e');
    });
    await Future.delayed(const Duration(seconds: 6));
    await _scanSub?.cancel();
    _scanSub = null;
    if (mounted) setState(() => _scanning = false);
  }

  Future<void> _open(DiscoveredDevice d) async {
    await _scanSub?.cancel();
    _scanSub = null;
    setState(() => _scanning = false);
    final s = Session(d.id, d.name);
    if (!mounted) return;
    await Navigator.of(context).push(MaterialPageRoute(builder: (_) => SessionPage(session: s)));
    _loadFiles();
  }

  @override
  void dispose() {
    _scanSub?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    // Les boîtiers d'abord (veste en tête), puis le reste.
    int rank(String n) => n.startsWith('MAITRE') ? 0 : n.startsWith('SLAVE') ? 1 : 2;
    final list = _found.values.toList()
      ..sort((a, b) {
        final c = rank(a.name).compareTo(rank(b.name));
        return c != 0 ? c : b.rssi.compareTo(a.rssi);
      });
    final boxes = list.where((r) => rank(r.name) < 2).toList();
    return Scaffold(
      body: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          const Text('Se connecter à la veste (boîtier MAITRE) : elle enregistre son capteur et reçoit celui du vélo. '
              'Le vélo (SLAVE) seul n\'enregistre que son capteur.'),
          const SizedBox(height: 12),
          FilledButton.icon(
            onPressed: _scanning ? null : _scan,
            icon: const Icon(Icons.bluetooth_searching),
            label: Text(_scanning ? 'Recherche…' : 'Chercher les boîtiers'),
          ),
          if (_error.isNotEmpty) Padding(padding: const EdgeInsets.only(top: 8), child: Text(_error)),
          for (final r in boxes)
            Card(
              child: ListTile(
                leading: Icon(r.name.startsWith('MAITRE') ? Icons.checkroom : Icons.pedal_bike),
                title: Text(r.name),
                subtitle: Text('${r.name.startsWith('MAITRE') ? 'Veste' : 'Vélo'} — signal ${r.rssi} dBm'),
                trailing: const Icon(Icons.fiber_manual_record, color: Colors.red),
                onTap: () => _open(r),
              ),
            ),
          if (!_scanning && _found.isNotEmpty && boxes.isEmpty)
            const Padding(
                padding: EdgeInsets.only(top: 8),
                child: Text('Aucun boîtier trouvé. Un boîtier déjà connecté ailleurs (Chrome, Mac) n\'est pas visible.')),
          const SizedBox(height: 24),
          Text('Sorties enregistrées', style: Theme.of(context).textTheme.titleMedium),
          if (_files.isEmpty) const Text('Aucune pour l\'instant.'),
          for (final f in _files)
            ListTile(
              contentPadding: EdgeInsets.zero,
              title: Text(f.uri.pathSegments.last),
              subtitle: Text('${(f.lengthSync() / 1e6).toStringAsFixed(1)} Mo'),
              trailing: IconButton(
                icon: const Icon(Icons.ios_share),
                onPressed: () => SharePlus.instance.share(ShareParams(files: [XFile(f.path)])),
              ),
              onLongPress: () async {
                final ok = await showDialog<bool>(
                  context: context,
                  builder: (c) => AlertDialog(
                    title: const Text('Supprimer ce fichier ?'),
                    content: Text(f.uri.pathSegments.last),
                    actions: [
                      TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Annuler')),
                      TextButton(onPressed: () => Navigator.pop(c, true), child: const Text('Supprimer')),
                    ],
                  ),
                );
                if (ok == true) {
                  await f.delete();
                  _loadFiles();
                }
              },
            ),
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------- sortie

class SessionPage extends StatefulWidget {
  final Session session;
  const SessionPage({super.key, required this.session});
  @override
  State<SessionPage> createState() => _SessionPageState();
}

class _SessionPageState extends State<SessionPage> {
  Session get s => widget.session;
  Timer? _tick;

  @override
  void initState() {
    super.initState();
    s.addListener(_changed);
    s.start();
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => setState(() {}));
  }

  void _changed() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    _tick?.cancel();
    s.removeListener(_changed);
    if (!s.stopped) s.stop();
    super.dispose();
  }

  String _dur() {
    final ms = s.rec?.elapsedMs ?? 0;
    final t = Duration(milliseconds: ms);
    String two(int v) => v.toString().padLeft(2, '0');
    return '${t.inHours}:${two(t.inMinutes % 60)}:${two(t.inSeconds % 60)}';
  }

  Widget _row(String k, String v) => Padding(
        padding: const EdgeInsets.symmetric(vertical: 3),
        child: Row(crossAxisAlignment: CrossAxisAlignment.start, children: [
          SizedBox(width: 110, child: Text(k, style: const TextStyle(color: Colors.white60))),
          Expanded(child: Text(v)),
        ]),
      );

  String _rate(SeqTracker tracker) => tracker.received == 0
      ? '—'
      : '${tracker.received} reçues, pertes ${tracker.lossPct.toStringAsFixed(1)} %';

  Future<void> _finish() async {
    final ok = await showDialog<bool>(
      context: context,
      builder: (c) => AlertDialog(
        title: const Text('Terminer la sortie ?'),
        actions: [
          TextButton(onPressed: () => Navigator.pop(c, false), child: const Text('Continuer')),
          TextButton(onPressed: () => Navigator.pop(c, true), child: const Text('Terminer')),
        ],
      ),
    );
    if (ok == true) await s.stop();
  }

  @override
  Widget build(BuildContext context) {
    final p = s.lastPos;
    return PopScope(
      canPop: s.stopped,
      onPopInvokedWithResult: (didPop, _) {
        if (!didPop) _finish();
      },
      child: Scaffold(
        appBar: AppBar(title: Text(s.name)),
        body: ListView(padding: const EdgeInsets.all(16), children: [
          Row(children: [
            Icon(Icons.circle, size: 14, color: s.stopped ? Colors.grey : s.connected ? Colors.green : Colors.orange),
            const SizedBox(width: 8),
            Text(s.state, style: Theme.of(context).textTheme.titleLarge),
            const Spacer(),
            Text(_dur(), style: Theme.of(context).textTheme.titleLarge),
          ]),
          const SizedBox(height: 12),
          _row('Boîtier', '${s.role.isEmpty ? '…' : s.role}${s.firmware.isEmpty ? '' : ' — firmware ${s.firmware}'}'),
          _row('Capteur veste', _rate(s.vest)),
          _row('Capteur vélo', _rate(s.bike)),
          if (s.lastBike != null)
            _row('Vélo, dernière', s.lastBike!.map((v) => (v / 1000).toStringAsFixed(2)).join('  ') + ' g'),
          _row('GPS', s.gpsError.isNotEmpty
              ? s.gpsError
              : p == null
                  ? 'en attente'
                  : '${(p.speed * 3.6).toStringAsFixed(1)} km/h, précision ${p.accuracy.toStringAsFixed(0)} m'),
          _row('Armement', '${s.armed ? 'ARMÉ' : 'désarmé'}${s.forceArmed ? ' (forcé)' : ' (GPS)'}'
              '${s.boxArmed == null ? '' : s.boxArmed == s.armed ? ', confirmé par la veste' : ', envoi en cours…'}'),
          _row('Déclenchements', '${s.triggers}'),
          if (!s.stopped)
            SwitchListTile(
              contentPadding: EdgeInsets.zero,
              title: const Text('Forcer l\'armement (essai à l\'arrêt)'),
              value: s.forceArmed,
              onChanged: s.setForceArmed,
            ),
          _row('Reconnexions', '${s.reconnects}'),
          _row('Fichier', s.rec?.file.uri.pathSegments.last ?? '…'),
          const SizedBox(height: 12),
          if (!s.stopped)
            FilledButton.icon(onPressed: _finish, icon: const Icon(Icons.stop), label: const Text('Terminer la sortie'))
          else
            FilledButton.icon(
              onPressed: () => SharePlus.instance.share(ShareParams(files: [XFile(s.rec!.file.path)])),
              icon: const Icon(Icons.ios_share),
              label: const Text('Partager le fichier'),
            ),
          const SizedBox(height: 16),
          Text('Événements', style: Theme.of(context).textTheme.titleMedium),
          if (s.events.isEmpty) const Text('Aucun pour l\'instant.'),
          for (final e in s.events)
            _row(TimeOfDay.fromDateTime(e.at).format(context), e.text),
          const SizedBox(height: 16),
          const Text('L\'enregistrement continue écran verrouillé. Garder l\'application ouverte (pas fermée '
              'depuis le sélecteur d\'apps).', style: TextStyle(color: Colors.white60)),
        ]),
      ),
    );
  }
}
