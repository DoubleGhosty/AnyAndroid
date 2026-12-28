package android.media;

public interface IMediaRouter2 extends android.os.IInterface {
  void notifyRouterRegistered(java.util.List<MediaRoute2Info> currentRoutes, RoutingSessionInfo currentSystemSessionInfo);
  void notifySessionCreated(int requestId, RoutingSessionInfo sessionInfo);
}
