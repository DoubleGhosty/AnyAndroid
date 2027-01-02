package com.anyandroid.stt;

import java.io.IOException;

/** What a dictation listens to, 16-bit mono. One thread uses it, and closes it. */
interface Sound extends AutoCloseable {
  /** {@link #read}: the sound is over. */
  int END = -1;

  int sampleRate();

  void start() throws IOException;

  /** At most `samples.length` of them, soon: 0 when none came in the time they last. */
  int read(short[] samples) throws IOException;

  @Override
  void close();
}
