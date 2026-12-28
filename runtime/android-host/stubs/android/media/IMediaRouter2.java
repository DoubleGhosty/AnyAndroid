package android.media;

public interface IMediaRouter2 extends android.os.IInterface {
  void notifyRouterRegistered(java.util.List<MediaRoute2Info> currentRoutes, RoutingSessionInfo currentSystemSessionInfo);
  void notifyRoutesUpdated(java.util.List<MediaRoute2Info> routes);
  void notifySessionCreated(int requestId, RoutingSessionInfo sessionInfo);
}
