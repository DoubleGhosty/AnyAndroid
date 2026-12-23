// Interpreter benchmark (tools/dev/README.md): arithmetic loops; interface (bimorphic),
// virtual and field calls; an int array; StringBuilder, HashMap and ArrayList. Each part
// prints its time (System.nanoTime) twice; the second round is the one to compare.
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;

public class Bench {
  interface Shape { int area(); }
  static final class Sq implements Shape { final int s; Sq(int s) { this.s = s; } public int area() { return s * s; } }
  static final class Rect implements Shape { final int w, h; Rect(int w, int h) { this.w = w; this.h = h; } public int area() { return w * h; } }
  static abstract class Node { abstract int v(); int twice() { return v() * 2; } }
  static final class Leaf extends Node { int x; Leaf(int x) { this.x = x; } int v() { return x; } }
  int counter;
  void bump(int d) { counter += d; }

  static long arith(int n) {
    long acc = 0;
    for (int i = 0; i < n; i++) { acc += (i * 31) ^ (i >>> 3); acc %= 1000000007L; }
    return acc;
  }
  static int calls(int n) {
    Shape[] shapes = { new Sq(3), new Rect(2, 5) };
    Node leaf = new Leaf(7);
    Bench b = new Bench();
    int acc = 0;
    for (int i = 0; i < n; i++) {
      acc += shapes[i & 1].area();     // interface, bimorphic
      acc += leaf.twice();             // virtual + virtual
      b.bump(1);                       // virtual, field
    }
    return acc + b.counter;
  }
  static int arrays(int n) {
    int[] a = new int[1024];
    for (int r = 0; r < n / 1024; r++) for (int i = 0; i < 1024; i++) a[i] = a[(i * 7) & 1023] + i;
    return a[5];
  }
  static int collections(int n) {
    HashMap<Integer, String> m = new HashMap<>();
    List<String> l = new ArrayList<>();
    StringBuilder sb = new StringBuilder();
    for (int i = 0; i < n; i++) {
      sb.setLength(0);
      sb.append("k").append(i % 500);
      String s = sb.toString();
      m.put(i % 500, s);
      if (m.containsKey(i % 700)) l.add(s);
      if (l.size() > 1000) l.clear();
    }
    return m.size() + l.size();
  }
  public static void main(String[] args) {
    for (int round = 0; round < 2; round++) {
      long t0 = System.nanoTime(); long r1 = arith(2_000_000);
      long t1 = System.nanoTime(); int r2 = calls(1_000_000);
      long t2 = System.nanoTime(); int r3 = arrays(2_000_000);
      long t3 = System.nanoTime(); int r4 = collections(200_000);
      long t4 = System.nanoTime();
      System.out.println("arith " + (t1 - t0) / 1000000 + " ms (" + r1 + "), calls " + (t2 - t1) / 1000000 + " ms (" + r2
          + "), arrays " + (t3 - t2) / 1000000 + " ms (" + r3 + "), collections " + (t4 - t3) / 1000000 + " ms (" + r4 + ")");
    }
  }
}
