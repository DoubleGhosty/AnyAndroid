package android.security.keystore;

public final class KeyGenParameterSpec implements java.security.spec.AlgorithmParameterSpec {
  public static final class Builder {
    public Builder(String keystoreAlias, int purposes) {}

    public Builder setKeySize(int keySize) { throw new RuntimeException("stub"); }
    public Builder setAlgorithmParameterSpec(java.security.spec.AlgorithmParameterSpec spec) { throw new RuntimeException("stub"); }
    public Builder setBlockModes(String... blockModes) { throw new RuntimeException("stub"); }
    public Builder setEncryptionPaddings(String... paddings) { throw new RuntimeException("stub"); }
    public Builder setSignaturePaddings(String... paddings) { throw new RuntimeException("stub"); }
    public Builder setDigests(String... digests) { throw new RuntimeException("stub"); }
    public Builder setRandomizedEncryptionRequired(boolean required) { throw new RuntimeException("stub"); }
    public Builder setAttestationChallenge(byte[] challenge) { throw new RuntimeException("stub"); }
    public Builder setUserAuthenticationRequired(boolean required) { throw new RuntimeException("stub"); }
    public Builder setUserAuthenticationParameters(int timeout, int type) { throw new RuntimeException("stub"); }
    public Builder setIsStrongBoxBacked(boolean strongBox) { throw new RuntimeException("stub"); }
    public KeyGenParameterSpec build() { throw new RuntimeException("stub"); }
  }
}
