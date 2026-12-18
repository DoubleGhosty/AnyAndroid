package android.app.appsearch;

public final class GetSchemaResponse {
  public static final class Builder {
    public Builder() { throw new RuntimeException("stub"); }
    public Builder addSchema(AppSearchSchema s) { throw new RuntimeException("stub"); }
    public Builder setVersion(int v) { throw new RuntimeException("stub"); }
    public Builder addSchemaTypeNotDisplayedBySystem(String schemaType) { throw new RuntimeException("stub"); }
    public Builder setSchemaTypeVisibleToPackages(String schemaType, java.util.Set<PackageIdentifier> packageIdentifiers) { throw new RuntimeException("stub"); }
    public Builder setRequiredPermissionsForSchemaTypeVisibility(String schemaType, java.util.Set<java.util.Set<Integer>> visibleToPermissions) { throw new RuntimeException("stub"); }
    public Builder setPubliclyVisibleSchema(String schemaType, PackageIdentifier packageIdentifier) { throw new RuntimeException("stub"); }
    public Builder setSchemaTypeVisibleToConfigs(String schemaType, java.util.Set<SchemaVisibilityConfig> visibleToConfigs) { throw new RuntimeException("stub"); }
    public GetSchemaResponse build() { throw new RuntimeException("stub"); }
  }
}
