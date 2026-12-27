package aa.host;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Native executables started by an application (UNIXProcess.forkAndExec): the device path of a
 * dynamic executable (exec_echo, pushed with --push) is started with ProcessBuilder and spoken to
 * line by line on its standard input and output, as an application drives a GTP engine shipped in
 * its lib directory; then its exit status, its standard error (separate, then merged), an end of
 * input, a destroy(), and the programs that stay refused (the system's tools, a name searched in
 * PATH) or do not exist. "enfant": the program starts another copy of itself with posix_spawn, spoken
 * to by two pipes, which ends by its exit status, then by a signal. "faute": it writes where there is
 * no memory.
 */
public final class ExecProbe {
  private ExecProbe() {}

  public static void main(String[] args) throws Exception {
    String exe = args[0];
    refused("/system/bin/sh", "-c", "true");
    refused("sh");
    refused("/data/local/tmp/absent");

    ProcessBuilder pb = new ProcessBuilder(exe, "un argument");
    pb.environment().put("AA_EXEC_TEST", "oui");
    pb.directory(new File("/data/local/tmp"));
    Process p = pb.start();
    BufferedReader out = reader(p.getInputStream());
    BufferedReader err = reader(p.getErrorStream());
    OutputStream in = p.getOutputStream();
    System.out.println("1 : " + out.readLine());
    for (String command : new String[] {"bonjour moteur", "cwd", "enfant", "enfant tué"}) {
      in.write((command + "\n").getBytes(StandardCharsets.UTF_8));
      in.flush();
      System.out.println("« " + command + " » → « " + out.readLine() + " » puis « " + out.readLine() + " »");
    }
    in.write("quit 42\n".getBytes(StandardCharsets.UTF_8));
    in.flush();
    String line;
    while ((line = out.readLine()) != null) System.out.println("sortie : " + line);
    System.out.println("erreur : " + err.readLine());
    System.out.println("code : " + p.waitFor() + ", exitValue " + p.exitValue());

    // redirectErrorStream: standard error joins the output; the error stream is empty.
    Process merged = new ProcessBuilder(exe).redirectErrorStream(true).start();
    BufferedReader mout = reader(merged.getInputStream());
    merged.getOutputStream().write("quit 5\n".getBytes(StandardCharsets.UTF_8));
    merged.getOutputStream().flush();
    while ((line = mout.readLine()) != null) System.out.println("fusionnée : " + line);
    System.out.println("erreur fusionnée : " + merged.getErrorStream().read());
    System.out.println("code : " + merged.waitFor());

    // End of input (the output stream closed): fgets returns NULL, main returns 9.
    Process eof = Runtime.getRuntime().exec(new String[] {exe, "fin"});
    BufferedReader eout = reader(eof.getInputStream());
    System.out.println("fin : " + eout.readLine());
    eof.getOutputStream().close();
    System.out.println("fin, code : " + eof.waitFor());

    // exit(3) from the program itself.
    Process exited = new ProcessBuilder(exe).start();
    exited.getOutputStream().write("exit\n".getBytes(StandardCharsets.UTF_8));
    exited.getOutputStream().flush();
    System.out.println("exit, code : " + exited.waitFor());

    // exec: the program replaced by another, with the same streams, whose status is the process's.
    Process replaced = new ProcessBuilder(exe).start();
    BufferedReader rout = reader(replaced.getInputStream());
    System.out.println("avant exec : " + rout.readLine());
    replaced.getOutputStream().write("remplace\n".getBytes(StandardCharsets.UTF_8));
    replaced.getOutputStream().flush();
    System.out.println("après exec : " + rout.readLine());
    replaced.getOutputStream().write("quit 21\n".getBytes(StandardCharsets.UTF_8));
    replaced.getOutputStream().flush();
    while ((line = rout.readLine()) != null) System.out.println("après exec : " + line);
    System.out.println("après exec, code : " + replaced.waitFor());

    // A fault of the program: SIGSEGV, 0x80 + 11, and what debuggerd logs on its standard error.
    Process faulty = new ProcessBuilder(exe).start();
    BufferedReader ferr = reader(faulty.getErrorStream());
    faulty.getOutputStream().write("faute\n".getBytes(StandardCharsets.UTF_8));
    faulty.getOutputStream().flush();
    System.out.println("faute : " + ferr.readLine().replaceAll("tid \\d+", "tid N"));
    line = ferr.readLine();
    boolean placed = line.matches("F/DEBUG:   #00 pc [0-9a-f]{16}  .*exec_echo\\+0x[0-9a-f]+.*");
    System.out.println("faute, place : " + (placed ? "exec_echo" : line));
    while (ferr.readLine() != null) {}
    System.out.println("faute, code : " + faulty.waitFor());

    // destroy(): SIGKILL, 0x80 + 9.
    Process killed = new ProcessBuilder(exe).start();
    System.out.println("détruit : " + reader(killed.getInputStream()).readLine());
    killed.destroy();
    System.out.println("détruit, code : " + killed.waitFor());
    System.out.println("terminé");
  }

  private static BufferedReader reader(java.io.InputStream s) {
    return new BufferedReader(new InputStreamReader(s, StandardCharsets.UTF_8));
  }

  private static void refused(String... command) {
    try {
      new ProcessBuilder(command).start();
      System.out.println(command[0] + " : démarré ?!");
    } catch (IOException e) {
      System.out.println(command[0] + " : " + e.getMessage());
    }
  }
}
