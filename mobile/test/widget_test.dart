import 'package:acquisition/arming.dart';
import 'package:acquisition/protocol.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('trame décodée', () {
    // Même trame que tools/host_tests/test_stream_frame.c : seq 200,
    // ax=-1000 ay=17 az=1063 gx=-32768 gy=32767 gz=-1
    final bytes = [200, 0x18, 0xFC, 17, 0, 0x27, 0x04, 0x00, 0x80, 0xFF, 0x7F, 0xFF, 0xFF];
    final s = decodeFrame('%${_b64(bytes)}')!;
    expect(s.seq, 200);
    expect(s.v, [-1000, 17, 1063, -32768, 32767, -1]);
  });

  test('numéros déroulés, trous comptés, reprise sans perte', () {
    final t = SeqTracker();
    expect(t.push(254), 0);
    expect(t.push(255), 1);
    expect(t.push(1), 3); // 0 perdu
    expect(t.lost, 1);
    t.restart();
    expect(t.push(77), 4);
    expect(t.lost, 1);
    expect(t.received, 4);
  });

  test('armement GPS V.01', () {
    final a = Arming();
    // 1 position par seconde à 20 km/h : armé à 3 s.
    expect(a.update(0, 20), false);
    expect(a.update(1, 20), false);
    expect(a.update(2, 20), false);
    expect(a.update(3, 20), true);
    expect(a.armed, true);
    // Perte de signal 30 s : rien ne change.
    expect(a.update(33, null), false);
    expect(a.armed, true);
    // Lent 9 s : toujours armé ; 10 s : désarmé.
    for (var t = 40; t < 49; t++) {
      expect(a.update(t.toDouble(), 5), false);
    }
    expect(a.update(50, 5), true);
    expect(a.armed, false);
    // 12 km/h : ni armé ni désarmé.
    final b = Arming();
    for (var t = 0; t < 20; t++) {
      expect(b.update(t.toDouble(), 12), false);
    }
    // Rapide 2 s, trou de 5 s, rapide 2 s : pas armé (positions non suivies).
    final c = Arming();
    c.update(0, 20); c.update(1, 20); c.update(2, 20);
    c.update(7, 20); c.update(8, 20); c.update(9, 20);
    expect(c.armed, false);
    c.update(10, 20);
    expect(c.armed, true);
  });

  test('lignes recollées', () {
    final s = LineSplitter();
    expect(s.add('ESB,EV'.codeUnits), isEmpty);
    expect(s.add('T,TEST,1\n#ab'.codeUnits), ['ESB,EVT,TEST,1']);
    expect(s.add('c\n'.codeUnits), ['#abc']);
  });
}

String _b64(List<int> b) {
  const a = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  final out = StringBuffer();
  for (var i = 0; i < b.length; i += 3) {
    final n = (b[i] << 16) | ((i + 1 < b.length ? b[i + 1] : 0) << 8) | (i + 2 < b.length ? b[i + 2] : 0);
    out.write(a[(n >> 18) & 63]);
    out.write(a[(n >> 12) & 63]);
    if (i + 1 < b.length) out.write(a[(n >> 6) & 63]);
    if (i + 2 < b.length) out.write(a[n & 63]);
  }
  return out.toString();
}
