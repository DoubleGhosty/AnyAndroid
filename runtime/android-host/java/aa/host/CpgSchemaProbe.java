package aa.host;

/**
 * The AppSearch schema of GmsCore's People module (ProcessLauncher --probe, asynchronous): what
 * its CPG session manager does when it starts (fcxf's constructor): open its AppSearch session
 * (fbrp.b), then set its schema (fbrw.a, "CpgSchemaBuilder"), here twice, the second time as on a
 * later start. fbrw.a sets the schema with its nested types hidden from the system, reads it back
 * with getSchema and, if no type is reported hidden, rewrites the request a second time, which
 * Google's own check refuses (G3AttributionInfo "does not match the generated schema"): the
 * app_search service must give the visibility of the types back.
 */
public final class CpgSchemaProbe {
  private CpgSchemaProbe() {}

  public static Object run(Object app) {
    Thread t = new Thread(() -> {
      try {
        ClassLoader cl = (ClassLoader) app.getClass().getMethod("getClassLoader").invoke(app);
        Class<?> fbrp = Class.forName("fbrp", true, cl);
        Class<?> fbrw = Class.forName("fbrw", true, cl);
        Class<?> akf = Class.forName("akf", true, cl);
        Object future = fbrp.getMethod("b", android.content.Context.class).invoke(null, app);
        Object session = future.getClass().getMethod("get").invoke(future);
        java.lang.reflect.Method set = fbrw.getMethod("a", android.content.Context.class, akf);
        for (int i = 1; i <= 2; i++) {
          Object ok = set.invoke(null, app, session);
          System.out.println("cpg : schéma " + i + " " + ok);
          if (!Boolean.TRUE.equals(ok)) throw new IllegalStateException("schéma " + i + " refusé");
        }
        Object schemaFuture = akf.getMethod("d").invoke(session);
        Object response = schemaFuture.getClass().getMethod("get").invoke(schemaFuture);
        Object hidden = response.getClass().getMethod("b").invoke(response);
        System.out.println("cpg : cachés au système " + new java.util.TreeSet<Object>((java.util.Set<?>) hidden));
      } catch (Throwable e) {
        Throwable cause = e instanceof java.lang.reflect.InvocationTargetException ? e.getCause() : e;
        System.out.println("cpg : échec " + cause);
      }
      ProcessLauncher.endFromProbe();
    }, "CpgSchemaProbe");
    t.start();
    return Boolean.FALSE;
  }
}
