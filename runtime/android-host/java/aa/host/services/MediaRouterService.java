package aa.host.services;

import android.content.res.Resources;
import android.media.IMediaRouter2;
import android.media.IMediaRouterClient;
import android.media.IMediaRouterService;
import android.media.MediaRoute2Info;
import android.media.MediaRouterClientState;
import android.media.RoutingChangeInfo;
import android.media.RoutingSessionInfo;
import android.media.SuggestedDeviceInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.RemoteCallbackList;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "media_router" service (MediaRouterService and MediaRouter2ServiceImpl of Android 17) of a device with one audio
 * output, its speaker, and no other route: no Bluetooth adapter (LegacyDeviceRouteController), no remote display, no
 * route provider of an application. A client without the system's routing permissions sees the default route and the
 * system session that plays on it (SystemMediaRoute2Provider.getDefaultRoute, getDefaultSessionInfo).
 *
 * Not done: route providers (MediaRoute2ProviderService), managers (MediaRouter2Manager) and proxy routers.
 */
public final class MediaRouterService extends IMediaRouterService.Stub {
  /** MediaRoute2Provider.mUniqueId of the system's provider. */
  private static final String PROVIDER_ID = "com.android.server.media/.SystemMediaRoute2Provider";
  private static final String DEFAULT_ROUTE_ID = "DEFAULT_ROUTE";
  private static final int STREAM_MUSIC = 3;

  private final PackageService packages;
  private final AudioService audio;

  public MediaRouterService(PackageService packages, AudioService audio) {
    this.packages = packages;
    this.audio = audio;
    audio.volumes.setMusicListener(this::musicVolumeChanged);
  }

  private void validatePackageName(String packageName, String error) {
    String[] own = packageName == null ? null : packages.getPackagesForUid(Binder.getCallingUid());
    if (own != null) for (String p : own) if (p.equals(packageName)) return;
    throw new SecurityException(error);
  }

  // --- MediaRouter ---

  public void registerClientAsUser(IMediaRouterClient client, String packageName, int userId) {
    validatePackageName(packageName, "packageName must match the calling uid");
  }

  public void unregisterClient(IMediaRouterClient client) {}

  /** The routes of remote displays, for a client that may configure them: there is none. */
  public MediaRouterClientState getState(IMediaRouterClient client) {
    boolean trusted = packages.checkUidPermission("android.permission.CONFIGURE_WIFI_DISPLAY", Binder.getCallingUid()) == 0;
    return trusted ? new MediaRouterClientState() : null;
  }

  public void setDiscoveryRequest(IMediaRouterClient client, int routeTypes, boolean activeScan) {}

  public void setSelectedRoute(IMediaRouterClient client, String routeId, boolean explicit) {}

  // --- MediaRouter2 ---

  /** LegacyDeviceRouteController.createRouteFromAudioInfo, under the identifier of the default route. */
  private MediaRoute2Info defaultRoute() {
    Resources res = Resources.getSystem();
    int suitability = res.getInteger(res.getIdentifier("config_mediaRouter_builtInSpeakerSuitability", "integer", "android"));
    return new MediaRoute2Info.Builder(DEFAULT_ROUTE_ID,
            res.getString(res.getIdentifier("default_audio_route_name", "string", "android")))
        .setVolumeHandling(1)  // PLAYBACK_VOLUME_VARIABLE
        .setVolume(audio.getStreamVolume(STREAM_MUSIC))
        .setVolumeMax(audio.getStreamMaxVolume(STREAM_MUSIC))
        .setType(2)  // TYPE_BUILTIN_SPEAKER
        .addFeature("android.media.route.feature.LIVE_AUDIO")
        .addFeature("android.media.route.feature.LIVE_VIDEO")
        .addFeature("android.media.route.feature.LOCAL_PLAYBACK")
        .setConnectionState(2)  // CONNECTION_STATE_CONNECTED
        .setSuitabilityStatus(suitability < 0 || suitability > 2 ? 0 : suitability)
        .setSystemRoute(true)
        .setProviderId(PROVIDER_ID)
        .build();
  }

  private List<MediaRoute2Info> routes() {
    List<MediaRoute2Info> out = new ArrayList<>();
    out.add(defaultRoute());
    return out;
  }

  public List<MediaRoute2Info> getSystemRoutes(String callerPackageName, boolean isProxyRouter) {
    validatePackageName(callerPackageName, "callerPackageName does not match calling uid.");
    return routes();
  }

  public RoutingSessionInfo getSystemSessionInfo() {
    return new RoutingSessionInfo.Builder("SYSTEM_SESSION", "")
        .setProviderId(PROVIDER_ID)
        .setSystemSession(true)
        .addSelectedRoute(DEFAULT_ROUTE_ID)
        .build();
  }

  private final RemoteCallbackList<IMediaRouter2> routers = new RemoteCallbackList<>();

  /** SystemMediaRoute2Provider.updateVolume: the default route has the volume of the music, its only change. */
  private void musicVolumeChanged() {
    List<MediaRoute2Info> routes = routes();
    synchronized (routers) {
      int n = routers.beginBroadcast();
      for (int i = 0; i < n; i++) {
        try {
          routers.getBroadcastItem(i).notifyRoutesUpdated(routes);
        } catch (Exception e) {  // its process died
          System.err.println("W/MediaRouterService: notifyRoutesUpdated: " + e);
        }
      }
      routers.finishBroadcast();
    }
  }

  private boolean isRegistered(IMediaRouter2 router) {
    synchronized (routers) {
      boolean found = false;
      for (int i = routers.beginBroadcast() - 1; i >= 0; i--) found |= routers.getBroadcastItem(i).asBinder() == router.asBinder();
      routers.finishBroadcast();
      return found;
    }
  }

  /** SystemMediaRoute2Provider.setRouteVolume: the volume of the music, as the system sets it. */
  public void setRouteVolumeWithRouter2(IMediaRouter2 router, MediaRoute2Info route, int volume) {
    if (router == null) throw new NullPointerException("router must not be null");
    if (route == null) throw new NullPointerException("route must not be null");
    if ((PROVIDER_ID + ":" + DEFAULT_ROUTE_ID).equals(route.getId()) && isRegistered(router)) {
      audio.volumes.set(STREAM_MUSIC, volume, 0, "android", 1000);
    }
  }

  /** The router learns the routes of the moment (UserHandler.notifyRouterRegistered). */
  public void registerRouter2(IMediaRouter2 router, String packageName) {
    validatePackageName(packageName, "packageName must match the calling uid");
    routers.register(router, null);
    router.notifyRouterRegistered(routes(), getSystemSessionInfo());
  }

  public void unregisterRouter2(IMediaRouter2 router) {
    routers.unregister(router);
  }

  /** No application suggests a device. */
  public Map<String, List<SuggestedDeviceInfo>> getDeviceSuggestionsWithRouter2(IMediaRouter2 router) {
    return new HashMap<>();
  }

  /**
   * The default route already plays in the system session (SystemMediaRoute2Provider.requestCreateSession); for any
   * other route no provider answers, the session is refused (RouterRecord.notifySessionCreationFailed).
   */
  public void requestCreateSessionWithRouter2(IMediaRouter2 router, int requestId, long managerRequestId,
      RoutingSessionInfo oldSession, MediaRoute2Info route, RoutingChangeInfo routingChangeInfo, Bundle sessionHints) {
    boolean own = route != null && (PROVIDER_ID + ":" + DEFAULT_ROUTE_ID).equals(route.getId());
    router.notifySessionCreated(requestId, own ? getSystemSessionInfo() : null);
  }
}
