package aa.host;

import android.app.appsearch.aidl.AppSearchBatchResultParcel;
import android.app.appsearch.aidl.AppSearchResultParcel;
import android.app.appsearch.aidl.IAppSearchBatchResultCallback;
import android.app.appsearch.aidl.IAppSearchResultCallback;
import android.os.ServiceManager;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * The "app_search" service through the framework's own requests and results (the AIDL
 * parcelables AppSearchSession sends, built from the public AppSearchSchema, GenericDocument and
 * SearchSpec builders): a database's schema, documents, searches and their pages, removals,
 * a caller that is not who it says. A host probe has no Context for AppSearchManager itself.
 */
public final class AppSearchProbe {
  private static final String DB = "notes-db";
  private static String pkg;
  private static Object source;
  private static Object user;

  private AppSearchProbe() {}

  /** IAppSearchResultCallback: the service answers before its call returns. */
  static final class Result extends IAppSearchResultCallback.Stub {
    AppSearchResultParcel parcel;

    public void onResult(AppSearchResultParcel result) {
      parcel = result;
    }
  }

  static final class Batch extends IAppSearchBatchResultCallback.Stub {
    AppSearchBatchResultParcel parcel;
    AppSearchResultParcel error;

    public void onResult(AppSearchBatchResultParcel result) {
      parcel = result;
    }

    public void onSystemError(AppSearchResultParcel result) {
      error = result;
    }
  }

  private static Class<?> type(String name) {
    return Reflect.type(name.startsWith("android.") ? name : "android.app.appsearch." + name);
  }

  private static Object build(Object builder) {
    return Reflect.call(builder, "build");
  }

  /** The AppSearchResult of a call: its value on success, else "échec <code>". */
  private static Object value(AppSearchResultParcel parcel) {
    Object result = Reflect.call(parcel, "getResult");
    if ((Boolean) Reflect.call(result, "isSuccess")) return Reflect.call(result, "getResultValue");
    return "échec " + Reflect.call(result, "getResultCode");
  }

  private static Object service() {
    return ServiceManager.getService("app_search");
  }

  private static Object call(String method, Object request) {
    Result r = new Result();
    Reflect.call(service(), method, request, r);
    return value(r.parcel);
  }

  /** A batch result: each key with its value (a document's id) or failure code. */
  private static String batch(String method, Object request) {
    Batch b = new Batch();
    Reflect.call(service(), method, request, b);
    if (b.error != null) return "erreur " + value(b.error);
    Object result = Reflect.call(b.parcel, "getResult");
    Map<String, String> out = new TreeMap<>();
    Map<?, ?> successes = (Map<?, ?>) Reflect.call(result, "getSuccesses");
    for (Map.Entry<?, ?> e : successes.entrySet()) {
      Object v = e.getValue();
      out.put(String.valueOf(e.getKey()), v == null ? "ok" : String.valueOf(Reflect.call(v, "getSchemaType")));
    }
    Map<?, ?> failures = (Map<?, ?>) Reflect.call(result, "getFailures");
    for (Map.Entry<?, ?> e : failures.entrySet()) {
      out.put(String.valueOf(e.getKey()), "échec " + Reflect.call(e.getValue(), "getResultCode"));
    }
    return out.toString();
  }

  private static Object note(String id, String title, int score) {
    Object b = Reflect.newInstance(type("GenericDocument$Builder"), "notes", id, "Note");
    Reflect.call(b, "setPropertyString", "title", new String[] {title});
    Reflect.call(b, "setScore", score);
    Reflect.call(b, "setCreationTimestampMillis", 1000L * score);
    return Reflect.call(build(b), "getDocumentParcel");
  }

  private static Object schema(String type) {
    Object property = Reflect.newInstance(type("AppSearchSchema$StringPropertyConfig$Builder"), "title");
    Reflect.call(property, "setCardinality", 2);  // OPTIONAL
    Reflect.call(property, "setIndexingType", 2);  // INDEXING_TYPE_PREFIXES
    Reflect.call(property, "setTokenizerType", 1);  // TOKENIZER_TYPE_PLAIN
    Object b = Reflect.newInstance(type("AppSearchSchema$Builder"), type);
    Reflect.call(b, "addProperty", build(property));
    return build(b);
  }

  private static Object setSchema(List<Object> schemas, int version, String... hidden) {
    // The visibility of the types, as AppSearchSession.setSchema sends it (InternalVisibilityConfig).
    Object public_ = Reflect.newInstance(type("SetSchemaRequest$Builder"));
    Reflect.call(public_, "addSchemas", new ArrayList<>(schemas));
    for (String t : hidden) Reflect.call(public_, "setSchemaTypeDisplayedBySystem", t, false);
    Object visibility = Reflect.callStatic(type("InternalVisibilityConfig"), "toInternalVisibilityConfigs", build(public_));
    Object request = Reflect.newInstance(type("aidl.SetSchemaAidlRequest"), source, DB, schemas, visibility, false,
        version, user, 0L, 0, null);
    Object response = call("setSchema", request);
    if (response instanceof String) return response;
    Object set = Reflect.call(response, "getSetSchemaResponse");
    return "supprimés " + new java.util.TreeSet<Object>((java.util.Set<?>) Reflect.call(set, "getDeletedTypes"));
  }

  private static Object put(Object... docs) {
    Object parcel = Reflect.newInstance(type("aidl.DocumentsParcel"), new ArrayList<>(Arrays.asList(docs)), new ArrayList<>());
    return batch("putDocuments", Reflect.newInstance(type("aidl.PutDocumentsAidlRequest"), source, DB, parcel, user, 0L));
  }

  private static Object spec(int termMatch, int ranking, int perPage) {
    Object b = Reflect.newInstance(type("SearchSpec$Builder"));
    Reflect.call(b, "setTermMatch", termMatch);
    Reflect.call(b, "setRankingStrategy", ranking);
    Reflect.call(b, "setResultCountPerPage", perPage);
    return build(b);
  }

  /** The ids of a page of results, and whether a next page token came with it. */
  private static String ids(Object page) {
    if (page instanceof String) return (String) page;
    List<String> out = new ArrayList<>();
    for (Object result : (List<?>) Reflect.call(page, "getResults")) {
      Object doc = Reflect.call(result, "getGenericDocument");
      out.add(Reflect.call(doc, "getId") + "=" + Reflect.call(doc, "getPropertyString", "title"));
    }
    return out + ((Long) Reflect.call(page, "getNextPageToken") != 0 ? " +page" : "");
  }

  private static Object search(String query, Object spec) {
    return call("search", Reflect.newInstance(type("aidl.SearchAidlRequest"), source, DB, query, spec, user, 0L));
  }

  private static Object nextPage(Object page) {
    long token = (Long) Reflect.call(page, "getNextPageToken");
    return call("getNextPage", Reflect.newInstance(type("aidl.GetNextPageAidlRequest"), source, DB, token, 0, user, 0L,
        false, Integer.MAX_VALUE));
  }

  public static void main(String[] args) {
    int uid = android.os.Binder.getCallingUid();
    Object pm = ServiceManager.getService("package");
    pkg = (String) Reflect.call(pm, "getNameForUid", uid);
    user = Reflect.callStatic(type("android.os.UserHandle"), "of", 0);
    source = Reflect.newInstance(type("aidl.AppSearchAttributionSource"), pkg, uid, android.os.Process.myPid());
    System.out.println("session : " + call("initialize", Reflect.newInstance(type("aidl.InitializeAidlRequest"), source, user, 0L)));

    System.out.println("schéma : " + setSchema(new ArrayList<>(Arrays.asList(schema("Note"), schema("Ancien"))), 1));
    Object old = Reflect.call(build(Reflect.newInstance(type("GenericDocument$Builder"), "notes", "vieux", "Ancien")), "getDocumentParcel");
    System.out.println("documents : " + put(note("n1", "Courses du marché", 1), note("n2", "Marché de Noël", 3),
        note("n3", "Liste de lecture", 2), old, Reflect.call(build(Reflect.newInstance(type("GenericDocument$Builder"),
            "notes", "inconnu", "Inconnu")), "getDocumentParcel")));
    System.out.println("schéma v2 : " + setSchema(new ArrayList<>(Arrays.asList(schema("Note"))), 2, "Note"));
    Object schemaResponse = call("getSchema", Reflect.newInstance(type("aidl.GetSchemaAidlRequest"), source, pkg, DB, user, 0L, false));
    System.out.println("lu : version " + Reflect.call(schemaResponse, "getVersion") + ", types "
        + ((java.util.Set<?>) Reflect.call(schemaResponse, "getSchemas")).size() + ", cachés au système "
        + Reflect.call(schemaResponse, "getSchemaTypesNotDisplayedBySystem"));

    Object get = build(Reflect.call(Reflect.newInstance(type("GetByDocumentIdRequest$Builder"), "notes"), "addIds",
        (Object) new String[] {"n1", "vieux", "absent"}));
    System.out.println("lecture : " + batch("getDocuments", Reflect.newInstance(type("aidl.GetDocumentsAidlRequest"),
        source, pkg, DB, get, user, 0L, false)));

    // "marché" in two notes, by document score, one per page.
    Object page = search("marché", spec(1, 1, 1));
    System.out.println("recherche « marché » : " + ids(page) + ", suite " + ids(nextPage(page)));
    System.out.println("préfixe « lec » : " + ids(search("lec", spec(2, 2, 10))) + ", exact « lec » " + ids(search("lec", spec(1, 2, 10))));
    System.out.println("tout, par date : " + ids(search("", spec(1, 2, 10))));
    System.out.println("espaces : " + call("getNamespaces", Reflect.newInstance(type("aidl.GetNamespacesAidlRequest"), source, DB, user, 0L)));
    Object storage = call("getStorageInfo", Reflect.newInstance(type("aidl.GetStorageInfoAidlRequest"), source, DB, user, 0L));
    System.out.println("stockage : " + Reflect.call(storage, "getAliveDocumentsCount") + " documents, "
        + Reflect.call(storage, "getAliveNamespacesCount") + " espace(s), taille " + ((Long) Reflect.call(storage, "getSizeBytes") > 0));

    Object remove = build(Reflect.call(Reflect.newInstance(type("RemoveByDocumentIdRequest$Builder"), "notes"), "addIds",
        (Object) new String[] {"n3", "absent"}));
    System.out.println("suppression : " + batch("removeByDocumentId", Reflect.newInstance(type("aidl.RemoveByDocumentIdAidlRequest"),
        source, DB, remove, user, 0L)));
    System.out.println("suppression par requête « noël » : " + call("removeByQuery", Reflect.newInstance(type("aidl.RemoveByQueryAidlRequest"),
        source, DB, "noël", spec(1, 0, 10), user, 0L)) + ", reste " + ids(search("", spec(1, 0, 10))));

    Object other = Reflect.newInstance(type("aidl.AppSearchAttributionSource"), "com.example.autre", uid, android.os.Process.myPid());
    System.out.println("autre paquet : " + call("initialize", Reflect.newInstance(type("aidl.InitializeAidlRequest"), other, user, 0L)));
    setSchema(new ArrayList<>(), 3);
    System.out.println("nettoyé : " + ids(search("", spec(1, 0, 10))));
  }
}
