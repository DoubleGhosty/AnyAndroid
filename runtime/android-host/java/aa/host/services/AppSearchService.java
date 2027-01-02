package aa.host.services;

import android.app.appsearch.AppSearchBatchResult;
import android.app.appsearch.AppSearchResult;
import android.app.appsearch.AppSearchSchema;
import android.app.appsearch.GenericDocument;
import android.app.appsearch.GetSchemaResponse;
import android.app.appsearch.InternalSetSchemaResponse;
import android.app.appsearch.InternalVisibilityConfig;
import android.app.appsearch.SchemaVisibilityConfig;
import android.app.appsearch.SearchResult;
import android.app.appsearch.SearchResultPage;
import android.app.appsearch.SearchSpec;
import android.app.appsearch.SetSchemaResponse;
import android.app.appsearch.StorageInfo;
import android.app.appsearch.aidl.AppSearchBatchResultParcel;
import android.app.appsearch.aidl.AppSearchResultParcel;
import android.app.appsearch.aidl.IAppSearchBatchResultCallback;
import android.app.appsearch.aidl.IAppSearchManager;
import android.app.appsearch.aidl.IAppSearchResultCallback;
import android.app.appsearch.safeparcel.GenericDocumentParcel;
import android.app.appsearch.safeparcel.PropertyParcel;
import android.os.Binder;
import android.os.Parcel;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/**
 * The "app_search" service (AppSearchManagerService of the AppSearch module) that
 * AppSearchManager, AppSearchSession and SearchResults of the framework talk to, with its own
 * small store instead of the module's Icing index.
 *
 * <p>What is reproduced: one store per package and database, as AppSearchImpl prefixes them;
 * the caller's package checked against its uid; setSchema (the schemas and their version; a type
 * that disappears takes its documents with it and is reported deleted; the visibility settings of
 * each type, kept as the VisibilityStore does and given back to the owner by getSchema: hidden
 * from the system, visible to packages, permissions, publicly visible, visible to configs);
 * putDocuments (a document
 * of an unknown type is refused, RESULT_NOT_FOUND), getDocuments, removeByDocumentId,
 * removeByQuery, getNamespaces, getStorageInfo, reportUsage; search and its pages (the next page
 * token, getNextPage, invalidateNextPageToken) with the filters of SearchSpec on schema types,
 * namespaces, packages and document ids, and its ranking by document score, creation time,
 * usage or relevance, in either order; documents past their time-to-live are gone. The store is
 * written to /data/system_ce/0/appsearch of the sandbox, documents and schemas in their own
 * Parcel form, at each change and at persistToDisk.
 *
 * <p>The query language is reduced to its terms: an empty query matches every document, each
 * term must appear (all terms, AND) among the words of the document's string properties,
 * nested documents included; TERM_MATCH_PREFIX accepts a word that starts with the term. Not
 * done: operators, property restricts and functions of the query language; projections and
 * snippets (whole documents are returned); joins; schema compatibility checks (a changed type is
 * accepted as is) and migrations; applying visibility to other packages (another package's databases are
 * not seen: getDocuments of another target package finds nothing, globalSearch searches the
 * caller's own databases); observers (registered, never called); search suggestions (none);
 * blobs, putDocumentsFromFile and writeSearchResultsToFile (refused).
 */
public final class AppSearchService extends IAppSearchManager.Stub {
  // AppSearchResult.RESULT_*
  private static final int RESULT_INTERNAL_ERROR = 2, RESULT_INVALID_ARGUMENT = 3, RESULT_NOT_FOUND = 6,
      RESULT_SECURITY_ERROR = 8;
  // SearchSpec.RANKING_STRATEGY_*, ORDER_*, TERM_MATCH_*
  private static final int RANKING_NONE = 0, RANKING_DOCUMENT_SCORE = 1, RANKING_CREATION_TIMESTAMP = 2,
      RANKING_RELEVANCE_SCORE = 3, RANKING_USAGE_COUNT = 4, RANKING_USAGE_LAST_USED = 5;
  private static final int ORDER_DESCENDING = 0;
  private static final int TERM_MATCH_PREFIX = 2;

  /** A database of a package: its schema and documents, by namespace then id. */
  static final class Database {
    final String packageName;
    final String name;
    final Map<String, AppSearchSchema> schemas = new LinkedHashMap<>();
    /** The visibility of each type (AppSearchImpl's VisibilityStore). */
    final Map<String, InternalVisibilityConfig> visibility = new LinkedHashMap<>();
    int version;
    final Map<String, Map<String, GenericDocumentParcel>> documents = new LinkedHashMap<>();
    /** Usage of each document ("namespace\0id"): count, then last use. */
    final Map<String, long[]> usage = new HashMap<>();

    Database(String packageName, String name) {
      this.packageName = packageName;
      this.name = name;
    }
  }

  /** The pages of a search not yet read, by next page token. */
  private static final class Pending {
    final int uid;
    final List<SearchResult> rest;
    final int perPage;

    Pending(int uid, List<SearchResult> rest, int perPage) {
      this.uid = uid;
      this.rest = rest;
      this.perPage = perPage;
    }
  }

  private final PackageService packages;
  private final File store;
  private final Map<String, Database> databases = new LinkedHashMap<>();
  private final Map<Long, Pending> pages = new HashMap<>();
  private final java.util.Random tokens = new java.security.SecureRandom();

  public AppSearchService(PackageService packages) {
    this(packages, new File("/data/system_ce/0/appsearch/aa-appsearch.bin"));
    packages.changes.onRemoval(r -> {  // handlePackageRemoved
      if (r.dataRemoved) clearPackageData(r.packageName);
    });
  }

  private synchronized void clearPackageData(String packageName) {
    if (databases.values().removeIf(d -> d.packageName.equals(packageName))) save();
  }

  AppSearchService(PackageService packages, File store) {
    this.packages = packages;
    this.store = store;
    load();
  }

  // --- Callers -------------------------------------------------------------------------------

  /** The caller's package, which must be its own (AppSearchManagerService.verifyCaller). */
  private String caller(android.app.appsearch.aidl.AppSearchAttributionSource source) {
    String pkg = source == null ? null : source.getPackageName();
    int uid = Binder.getCallingUid();
    if (pkg == null || packages.getPackageUid(pkg, 0, 0) != uid) {
      throw new SecurityException("Specified calling package [" + pkg + "] does not match the calling uid " + uid);
    }
    return pkg;
  }

  private static String key(String pkg, String db) {
    return pkg + "$" + db;
  }

  private Database database(String pkg, String name, boolean create) {
    Database d = databases.get(key(pkg, name));
    if (d == null && create) {
      d = new Database(pkg, name);
      databases.put(key(pkg, name), d);
    }
    return d;
  }

  private static void reply(IAppSearchResultCallback callback, AppSearchResultParcel result) {
    try {
      callback.onResult(result);
    } catch (android.os.RemoteException e) {
      // The client is gone, as AppSearchManagerService's invokeCallbackOnResult logs.
    }
  }

  private static AppSearchResultParcel failure(int code, String message) {
    return AppSearchResultParcel.fromFailedResult(AppSearchResult.newFailedResult(code, message));
  }

  /** The request runs, its failure reported to the callback as AppSearchResult codes. */
  private interface Work {
    AppSearchResultParcel run() throws Exception;
  }

  private void call(IAppSearchResultCallback callback, Work work) {
    AppSearchResultParcel result;
    try {
      synchronized (this) {
        result = work.run();
      }
    } catch (SecurityException e) {
      result = failure(RESULT_SECURITY_ERROR, e.getMessage());
    } catch (IllegalArgumentException e) {
      result = failure(RESULT_INVALID_ARGUMENT, e.getMessage());
    } catch (Exception e) {
      result = failure(RESULT_INTERNAL_ERROR, String.valueOf(e));
    }
    reply(callback, result);
  }

  // --- Sessions and schemas ------------------------------------------------------------------

  public void initialize(android.app.appsearch.aidl.InitializeAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      caller(request.getCallerAttributionSource());
      return AppSearchResultParcel.fromVoid();
    });
  }

  /**
   * setSchema: the new types replace the database's; a type left out is deleted with its
   * documents (SetSchemaResponse.getDeletedTypes).
   */
  public void setSchema(android.app.appsearch.aidl.SetSchemaAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      Database d = database(pkg, request.getDatabaseName(), true);
      Map<String, AppSearchSchema> next = new LinkedHashMap<>();
      for (AppSearchSchema s : request.getSchemas()) next.put(s.getSchemaType(), s);
      List<String> deleted = new ArrayList<>();
      for (String type : d.schemas.keySet()) if (!next.containsKey(type)) deleted.add(type);
      for (Map<String, GenericDocumentParcel> ns : d.documents.values()) {
        ns.values().removeIf(doc -> deleted.contains(doc.getSchemaType()));
      }
      d.documents.values().removeIf(Map::isEmpty);
      d.schemas.clear();
      d.schemas.putAll(next);
      d.visibility.clear();
      for (InternalVisibilityConfig v : request.getVisibilityConfigs()) {
        if (next.containsKey(v.getSchemaType())) d.visibility.put(v.getSchemaType(), v);
      }
      d.version = request.getSchemaVersion();
      save();
      SetSchemaResponse response = new SetSchemaResponse.Builder().addDeletedTypes(deleted).build();
      return AppSearchResultParcel.fromInternalSetSchemaResponse(InternalSetSchemaResponse.newSuccessfulSetSchemaResponse(response));
    });
  }

  public void getSchema(android.app.appsearch.aidl.GetSchemaAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      String target = request.getTargetPackageName() == null ? pkg : request.getTargetPackageName();
      GetSchemaResponse.Builder b = new GetSchemaResponse.Builder();
      Database d = target.equals(pkg) ? database(pkg, request.getDatabaseName(), false) : null;
      if (d != null) {
        for (AppSearchSchema s : d.schemas.values()) {
          b.addSchema(s);
          InternalVisibilityConfig v = d.visibility.get(s.getSchemaType());
          if (v != null) visibility(b, s.getSchemaType(), v);
        }
        b.setVersion(d.version);
      }
      return AppSearchResultParcel.fromGetSchemaResponse(b.build());
    });
  }

  /** The visibility of a type in GetSchemaResponse, as AppSearchImpl.getSchema gives it to the database's owner. */
  private static void visibility(GetSchemaResponse.Builder b, String type, InternalVisibilityConfig v) {
    if (v.isNotDisplayedBySystem()) b.addSchemaTypeNotDisplayedBySystem(type);
    SchemaVisibilityConfig c = v.getVisibilityConfig();
    if (!c.getAllowedPackages().isEmpty()) b.setSchemaTypeVisibleToPackages(type, new HashSet<>(c.getAllowedPackages()));
    if (!c.getRequiredPermissions().isEmpty()) {
      Set<Set<Integer>> permissions = new HashSet<>();
      for (Set<Integer> all : c.getRequiredPermissions()) permissions.add(new HashSet<>(all));
      b.setRequiredPermissionsForSchemaTypeVisibility(type, permissions);
    }
    if (c.getPubliclyVisibleTargetPackage() != null) b.setPubliclyVisibleSchema(type, c.getPubliclyVisibleTargetPackage());
    if (!v.getVisibleToConfigs().isEmpty()) b.setSchemaTypeVisibleToConfigs(type, v.getVisibleToConfigs());
  }

  public void getNamespaces(android.app.appsearch.aidl.GetNamespacesAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      Database d = database(pkg, request.getDatabaseName(), false);
      List<String> out = new ArrayList<>();
      if (d != null) {
        expire(d);
        for (Map.Entry<String, Map<String, GenericDocumentParcel>> e : d.documents.entrySet()) {
          if (!e.getValue().isEmpty()) out.add(e.getKey());
        }
      }
      java.util.Collections.sort(out);
      return AppSearchResultParcel.fromStringList(out);
    });
  }

  // --- Documents -----------------------------------------------------------------------------

  /** putDocuments: each document by id, refused when its schema type is unknown. */
  public void putDocuments(android.app.appsearch.aidl.PutDocumentsAidlRequest request, IAppSearchBatchResultCallback callback) {
    AppSearchBatchResult.Builder<String, Void> result = new AppSearchBatchResult.Builder<>();
    try {
      synchronized (this) {
        String pkg = caller(request.getCallerAttributionSource());
        Database d = database(pkg, request.getDatabaseName(), true);
        for (GenericDocumentParcel doc : request.getDocumentsParcel().getDocumentParcels()) {
          if (!d.schemas.containsKey(doc.getSchemaType())) {
            result.setFailure(doc.getId(), RESULT_NOT_FOUND, "Schema type config '" + pkg + "$" + d.name + "/"
                + doc.getSchemaType() + "' not found");
            continue;
          }
          d.documents.computeIfAbsent(doc.getNamespace(), k -> new LinkedHashMap<>()).remove(doc.getId());
          d.documents.get(doc.getNamespace()).put(doc.getId(), doc);
          result.setSuccess(doc.getId(), null);
        }
        save();
      }
    } catch (SecurityException e) {
      systemError(callback, failure(RESULT_SECURITY_ERROR, e.getMessage()));
      return;
    }
    try {
      callback.onResult(AppSearchBatchResultParcel.fromStringToVoid(result.build()));
    } catch (android.os.RemoteException e) {
      // client gone
    }
  }

  private static void systemError(IAppSearchBatchResultCallback callback, AppSearchResultParcel error) {
    try {
      callback.onSystemError(error);
    } catch (android.os.RemoteException e) {
      // client gone
    }
  }

  public void getDocuments(android.app.appsearch.aidl.GetDocumentsAidlRequest request, IAppSearchBatchResultCallback callback) {
    AppSearchBatchResult.Builder<String, GenericDocumentParcel> result = new AppSearchBatchResult.Builder<>();
    try {
      synchronized (this) {
        String pkg = caller(request.getCallerAttributionSource());
        String target = request.getTargetPackageName() == null ? pkg : request.getTargetPackageName();
        android.app.appsearch.GetByDocumentIdRequest get = request.getGetByDocumentIdRequest();
        Database d = target.equals(pkg) ? database(pkg, request.getDatabaseName(), false) : null;
        if (d != null) expire(d);
        Map<String, GenericDocumentParcel> ns = d == null ? null : d.documents.get(get.getNamespace());
        for (String id : get.getIds()) {
          GenericDocumentParcel doc = ns == null ? null : ns.get(id);
          if (doc == null) {
            result.setFailure(id, RESULT_NOT_FOUND, "Document (" + get.getNamespace() + ", " + id + ") not found.");
          } else {
            result.setSuccess(id, doc);
          }
        }
      }
    } catch (SecurityException e) {
      systemError(callback, failure(RESULT_SECURITY_ERROR, e.getMessage()));
      return;
    }
    try {
      callback.onResult(AppSearchBatchResultParcel.fromStringToGenericDocumentParcel(result.build()));
    } catch (android.os.RemoteException e) {
      // client gone
    }
  }

  public void removeByDocumentId(android.app.appsearch.aidl.RemoveByDocumentIdAidlRequest request,
      IAppSearchBatchResultCallback callback) {
    AppSearchBatchResult.Builder<String, Void> result = new AppSearchBatchResult.Builder<>();
    try {
      synchronized (this) {
        String pkg = caller(request.getCallerAttributionSource());
        android.app.appsearch.RemoveByDocumentIdRequest remove = request.getRemoveByDocumentIdRequest();
        Database d = database(pkg, request.getDatabaseName(), false);
        Map<String, GenericDocumentParcel> ns = d == null ? null : d.documents.get(remove.getNamespace());
        for (String id : remove.getIds()) {
          if (ns != null && ns.remove(id) != null) {
            result.setSuccess(id, null);
          } else {
            result.setFailure(id, RESULT_NOT_FOUND, "Document (" + remove.getNamespace() + ", " + id + ") not found.");
          }
        }
        if (d != null) {
          d.documents.values().removeIf(Map::isEmpty);
          save();
        }
      }
    } catch (SecurityException e) {
      systemError(callback, failure(RESULT_SECURITY_ERROR, e.getMessage()));
      return;
    }
    try {
      callback.onResult(AppSearchBatchResultParcel.fromStringToVoid(result.build()));
    } catch (android.os.RemoteException e) {
      // client gone
    }
  }

  public void removeByQuery(android.app.appsearch.aidl.RemoveByQueryAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      Database d = database(pkg, request.getDatabaseName(), false);
      if (d != null) {
        List<String> terms = terms(request.getQueryExpression());
        SearchSpec spec = request.getSearchSpec();
        for (Map.Entry<String, Map<String, GenericDocumentParcel>> ns : d.documents.entrySet()) {
          ns.getValue().values().removeIf(doc -> matches(d, doc, ns.getKey(), terms, spec) >= 0);
        }
        d.documents.values().removeIf(Map::isEmpty);
        save();
      }
      return AppSearchResultParcel.fromVoid();
    });
  }

  public void reportUsage(android.app.appsearch.aidl.ReportUsageAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      String target = request.getTargetPackageName() == null ? pkg : request.getTargetPackageName();
      android.app.appsearch.ReportUsageRequest usage = request.getReportUsageRequest();
      Database d = target.equals(pkg) ? database(pkg, request.getDatabaseName(), false) : null;
      Map<String, GenericDocumentParcel> ns = d == null ? null : d.documents.get(usage.getNamespace());
      if (ns == null || !ns.containsKey(usage.getDocumentId())) {
        return failure(RESULT_NOT_FOUND, "Document (" + usage.getNamespace() + ", " + usage.getDocumentId() + ") not found.");
      }
      long[] u = d.usage.computeIfAbsent(usage.getNamespace() + "\0" + usage.getDocumentId(), k -> new long[2]);
      u[0]++;
      u[1] = Math.max(u[1], usage.getUsageTimestampMillis());
      return AppSearchResultParcel.fromVoid();
    });
  }

  public void getStorageInfo(android.app.appsearch.aidl.GetStorageInfoAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      Database d = database(pkg, request.getDatabaseName(), false);
      int docs = 0;
      int namespaces = 0;
      long bytes = 0;
      if (d != null) {
        expire(d);
        for (Map<String, GenericDocumentParcel> ns : d.documents.values()) {
          if (ns.isEmpty()) continue;
          namespaces++;
          docs += ns.size();
          for (GenericDocumentParcel doc : ns.values()) bytes += parcelSize(doc);
        }
      }
      return AppSearchResultParcel.fromStorageInfo(new StorageInfo.Builder().setSizeBytes(bytes)
          .setAliveDocumentsCount(docs).setAliveNamespacesCount(namespaces).build());
    });
  }

  public void persistToDisk(android.app.appsearch.aidl.PersistToDiskAidlRequest request) {
    synchronized (this) {
      caller(request.getCallerAttributionSource());
      save();
    }
  }

  // --- Search --------------------------------------------------------------------------------

  public void search(android.app.appsearch.aidl.SearchAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      Database d = database(pkg, request.getDatabaseName(), false);
      List<Database> scope = new ArrayList<>();
      if (d != null) scope.add(d);
      return firstPage(scope, request.getSearchExpression(), request.getSearchSpec());
    });
  }

  /** globalSearch: here, the caller's own databases (no visibility to other packages). */
  public void globalSearch(android.app.appsearch.aidl.GlobalSearchAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      String pkg = caller(request.getCallerAttributionSource());
      List<Database> scope = new ArrayList<>();
      for (Database d : databases.values()) if (d.packageName.equals(pkg)) scope.add(d);
      return firstPage(scope, request.getSearchExpression(), request.getSearchSpec());
    });
  }

  public void getNextPage(android.app.appsearch.aidl.GetNextPageAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      caller(request.getCallerAttributionSource());
      Pending p = pages.remove(request.getNextPageToken());
      if (p == null || p.uid != Binder.getCallingUid()) {
        return AppSearchResultParcel.fromSearchResultPage(new SearchResultPage(0, new ArrayList<>()));
      }
      return page(p.uid, p.rest, p.perPage);
    });
  }

  public void invalidateNextPageToken(android.app.appsearch.aidl.InvalidateNextPageTokenAidlRequest request) {
    synchronized (this) {
      Pending p = pages.get(request.getNextPageToken());
      if (p != null && p.uid == Binder.getCallingUid()) pages.remove(request.getNextPageToken());
    }
  }

  private AppSearchResultParcel firstPage(List<Database> scope, String query, SearchSpec spec) {
    List<String> terms = terms(query);
    List<Object[]> hits = new ArrayList<>();  // {SearchResult builder data: database, doc, relevance}
    for (Database d : scope) {
      expire(d);
      if (!listed(spec.getFilterPackageNames(), d.packageName)) continue;
      for (Map.Entry<String, Map<String, GenericDocumentParcel>> ns : d.documents.entrySet()) {
        for (GenericDocumentParcel doc : ns.getValue().values()) {
          int relevance = matches(d, doc, ns.getKey(), terms, spec);
          if (relevance >= 0) hits.add(new Object[] {d, doc, relevance});
        }
      }
    }
    int strategy = spec.getRankingStrategy();
    Comparator<Object[]> order = Comparator.comparingDouble(h -> signal(strategy, h));
    if (strategy != RANKING_NONE) {
      hits.sort(spec.getOrder() == ORDER_DESCENDING ? order.reversed() : order);
    }
    List<SearchResult> results = new ArrayList<>();
    for (Object[] h : hits) {
      Database d = (Database) h[0];
      results.add(new SearchResult.Builder(d.packageName, d.name)
          .setGenericDocument(new GenericDocument((GenericDocumentParcel) h[1]))
          .setRankingSignal(strategy == RANKING_NONE ? 0 : signal(strategy, h)).build());
    }
    int perPage = spec.getResultCountPerPage() > 0 ? spec.getResultCountPerPage() : 10;
    return page(Binder.getCallingUid(), results, perPage);
  }

  /** The ranking signal of a hit for a strategy (SearchResult.getRankingSignal). */
  private static double signal(int strategy, Object[] hit) {
    Database d = (Database) hit[0];
    GenericDocumentParcel doc = (GenericDocumentParcel) hit[1];
    long[] usage = d.usage.get(doc.getNamespace() + "\0" + doc.getId());
    switch (strategy) {
      case RANKING_DOCUMENT_SCORE: return doc.getScore();
      case RANKING_CREATION_TIMESTAMP: return doc.getCreationTimestampMillis();
      case RANKING_RELEVANCE_SCORE: return (Integer) hit[2];
      case RANKING_USAGE_COUNT: return usage == null ? 0 : usage[0];
      case RANKING_USAGE_LAST_USED: return usage == null ? 0 : usage[1];
      default: return 0;
    }
  }

  /** A page of results; the rest kept under a new token (0 when nothing is left). */
  private AppSearchResultParcel page(int uid, List<SearchResult> results, int perPage) {
    List<SearchResult> head = new ArrayList<>(results.subList(0, Math.min(perPage, results.size())));
    long token = 0;
    if (results.size() > perPage) {
      do {
        token = tokens.nextLong() & Long.MAX_VALUE;
      } while (token == 0 || pages.containsKey(token));
      pages.put(token, new Pending(uid, new ArrayList<>(results.subList(perPage, results.size())), perPage));
    }
    return AppSearchResultParcel.fromSearchResultPage(new SearchResultPage(token, head));
  }

  private static boolean listed(List<String> filter, String value) {
    return filter == null || filter.isEmpty() || filter.contains(value);
  }

  /** The lower-case terms of a query (its words; operators are not understood). */
  static List<String> terms(String query) {
    List<String> out = new ArrayList<>();
    if (query == null) return out;
    for (String t : query.toLowerCase(Locale.ROOT).split("[^\\p{L}\\p{N}_]+")) {
      if (!t.isEmpty()) out.add(t);
    }
    return out;
  }

  /**
   * Whether a document passes the spec's filters and holds every term: -1 if not, else its
   * relevance (the number of matching words).
   */
  private static int matches(Database d, GenericDocumentParcel doc, String namespace, List<String> terms, SearchSpec spec) {
    if (!listed(spec.getFilterSchemas(), doc.getSchemaType())) return -1;
    if (!listed(spec.getFilterNamespaces(), namespace)) return -1;
    if (!listed(spec.getFilterDocumentIds(), doc.getId())) return -1;
    if (terms.isEmpty()) return 0;
    List<String> words = new ArrayList<>();
    words(doc, words, 0);
    boolean prefix = spec.getTermMatch() == TERM_MATCH_PREFIX;
    int relevance = 0;
    for (String term : terms) {
      int hits = 0;
      for (String w : words) if (prefix ? w.startsWith(term) : w.equals(term)) hits++;
      if (hits == 0) return -1;
      relevance += hits;
    }
    return relevance;
  }

  /** The words of a document's string properties, nested documents included. */
  private static void words(GenericDocumentParcel doc, List<String> out, int depth) {
    if (doc == null || depth > 8) return;
    for (PropertyParcel p : doc.getProperties()) {
      String[] strings = p.getStringValues();
      if (strings != null) for (String s : strings) out.addAll(terms(s));
      GenericDocumentParcel[] nested = p.getDocumentValues();
      if (nested != null) for (GenericDocumentParcel n : nested) words(n, out, depth + 1);
    }
  }

  /** Documents past their time-to-live are deleted (creation time + TTL). */
  private static void expire(Database d) {
    long now = System.currentTimeMillis();
    for (Map<String, GenericDocumentParcel> ns : d.documents.values()) {
      ns.values().removeIf(doc -> doc.getTtlMillis() > 0 && doc.getCreationTimestampMillis() + doc.getTtlMillis() <= now);
    }
  }

  // --- Unsupported parts ---------------------------------------------------------------------

  public android.app.appsearch.aidl.AppSearchResultParcel registerObserverCallback(
      android.app.appsearch.aidl.RegisterObserverCallbackAidlRequest request,
      android.app.appsearch.aidl.IAppSearchObserverProxy observer) {
    synchronized (this) {
      caller(request.getCallerAttributionSource());
    }
    return AppSearchResultParcel.fromVoid();
  }

  public android.app.appsearch.aidl.AppSearchResultParcel unregisterObserverCallback(
      android.app.appsearch.aidl.UnregisterObserverCallbackAidlRequest request,
      android.app.appsearch.aidl.IAppSearchObserverProxy observer) {
    return AppSearchResultParcel.fromVoid();
  }

  public void searchSuggestion(android.app.appsearch.aidl.SearchSuggestionAidlRequest request, IAppSearchResultCallback callback) {
    call(callback, () -> {
      caller(request.getCallerAttributionSource());
      return AppSearchResultParcel.fromSearchSuggestionResultList(new ArrayList<>());
    });
  }

  private static void unsupported(IAppSearchResultCallback callback, String what) {
    reply(callback, failure(RESULT_INTERNAL_ERROR, what + " is not supported by AnyAndroid's app_search"));
  }

  public void putDocumentsFromFile(android.app.appsearch.aidl.PutDocumentsFromFileAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "putDocumentsFromFile");
  }

  public void writeSearchResultsToFile(android.app.appsearch.aidl.WriteSearchResultsToFileAidlRequest request,
      IAppSearchResultCallback callback) {
    unsupported(callback, "writeSearchResultsToFile");
  }

  public void openBlobForWrite(android.app.appsearch.aidl.OpenBlobForWriteAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "openBlobForWrite");
  }

  public void openBlobForRead(android.app.appsearch.aidl.OpenBlobForReadAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "openBlobForRead");
  }

  public void commitBlob(android.app.appsearch.aidl.CommitBlobAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "commitBlob");
  }

  public void removeBlob(android.app.appsearch.aidl.RemoveBlobAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "removeBlob");
  }

  public void setBlobVisibility(android.app.appsearch.aidl.SetBlobVisibilityAidlRequest request, IAppSearchResultCallback callback) {
    unsupported(callback, "setBlobVisibility");
  }

  // --- Storage -------------------------------------------------------------------------------

  private static final int MAGIC = 0x41415353;  // "AASS"
  private static final int VERSION = 2;  // 2: the visibility of the types

  private static long parcelSize(GenericDocumentParcel doc) {
    Parcel p = Parcel.obtain();
    try {
      doc.writeToParcel(p, 0);
      return p.dataSize();
    } finally {
      p.recycle();
    }
  }

  private static Object creator(String type) {
    return aa.host.Reflect.getStatic(aa.host.Reflect.type(type), "CREATOR");
  }

  private static Object create(Object creator, Parcel p) {
    return aa.host.Reflect.call(creator, "createFromParcel", p);
  }

  private void load() {
    if (!store.isFile()) return;
    Parcel p = Parcel.obtain();
    try {
      byte[] bytes = Files.readAllBytes(store.toPath());
      p.unmarshall(bytes, 0, bytes.length);
      p.setDataPosition(0);
      if (p.readInt() != MAGIC) throw new IOException("unknown format");
      int format = p.readInt();
      if (format != 1 && format != VERSION) throw new IOException("unknown format " + format);
      Object schemaCreator = creator("android.app.appsearch.AppSearchSchema");
      Object docCreator = creator("android.app.appsearch.safeparcel.GenericDocumentParcel");
      Object visibilityCreator = creator("android.app.appsearch.InternalVisibilityConfig");
      for (int n = p.readInt(); n > 0; n--) {
        Database d = new Database(p.readString(), p.readString());
        d.version = p.readInt();
        for (int s = p.readInt(); s > 0; s--) {
          AppSearchSchema schema = (AppSearchSchema) create(schemaCreator, p);
          d.schemas.put(schema.getSchemaType(), schema);
        }
        for (int v = format >= 2 ? p.readInt() : 0; v > 0; v--) {
          InternalVisibilityConfig config = (InternalVisibilityConfig) create(visibilityCreator, p);
          d.visibility.put(config.getSchemaType(), config);
        }
        for (int k = p.readInt(); k > 0; k--) {
          GenericDocumentParcel doc = (GenericDocumentParcel) create(docCreator, p);
          d.documents.computeIfAbsent(doc.getNamespace(), x -> new LinkedHashMap<>()).put(doc.getId(), doc);
        }
        for (int u = p.readInt(); u > 0; u--) {
          d.usage.put(p.readString(), new long[] {p.readLong(), p.readLong()});
        }
        databases.put(key(d.packageName, d.name), d);
      }
    } catch (IOException | RuntimeException e) {
      System.err.println("W/AppSearch: [AnyAndroid] index illisible, ignoré : " + e);
      databases.clear();
    } finally {
      p.recycle();
    }
  }

  private void save() {
    Parcel p = Parcel.obtain();
    byte[] bytes;
    try {
      p.writeInt(MAGIC);
      p.writeInt(VERSION);
      p.writeInt(databases.size());
      for (Database d : databases.values()) {
        p.writeString(d.packageName);
        p.writeString(d.name);
        p.writeInt(d.version);
        p.writeInt(d.schemas.size());
        for (AppSearchSchema s : d.schemas.values()) s.writeToParcel(p, 0);
        p.writeInt(d.visibility.size());
        for (InternalVisibilityConfig v : d.visibility.values()) v.writeToParcel(p, 0);
        Collection<GenericDocumentParcel> docs = new ArrayList<>();
        for (Map<String, GenericDocumentParcel> ns : d.documents.values()) docs.addAll(ns.values());
        p.writeInt(docs.size());
        for (GenericDocumentParcel doc : docs) doc.writeToParcel(p, 0);
        p.writeInt(d.usage.size());
        for (String k : new TreeSet<>(d.usage.keySet())) {
          p.writeString(k);
          p.writeLong(d.usage.get(k)[0]);
          p.writeLong(d.usage.get(k)[1]);
        }
      }
      bytes = p.marshall();
    } finally {
      p.recycle();
    }
    File dir = store.getParentFile();
    if (dir != null) dir.mkdirs();
    File tmp = new File(store.getPath() + ".tmp");
    try (FileOutputStream out = new FileOutputStream(tmp)) {
      out.write(bytes);
    } catch (IOException e) {
      throw new IllegalStateException("AppSearch index not written: " + e);
    }
    if (!tmp.renameTo(store)) throw new IllegalStateException("AppSearch index not replaced");
  }
}
