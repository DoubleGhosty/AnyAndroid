package aa.host.services;

import android.app.NotificationChannel;
import android.app.NotificationChannelGroup;
import android.content.res.Resources;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * The notification channels and channel groups of the application, as
 * com.android.server.notification.PreferencesHelper of android-17.0.0_r1 keeps them
 * (createNotificationChannel, createNotificationChannelGroup, getNotificationChannels,
 * getConversationNotificationChannel, deleteNotificationChannel, the default channel of
 * applications targeting an API below 26).
 *
 * <p>On a phone the service works on its own copies, unparceled from the binder call; here the
 * application shares the process, so channels and groups are copied in and out.
 *
 * <p>Not done: the policy file (channels are not kept between runs), the user's choices
 * (no settings screen: nothing is ever locked by the user), do-not-disturb access (no
 * application has it), the read permission of the sound URI (granted by system_server), metrics.
 */
final class NotificationChannels {
  /** NotificationChannel.DEFAULT_CHANNEL_ID. */
  static final String DEFAULT_CHANNEL_ID = "miscellaneous";
  /** NotificationManager.NOTIFICATION_CHANNELS_CACHE_API, NOTIFICATION_CHANNEL_GROUPS_CACHE_API. */
  private static final String CHANNELS_CACHE_API = "getNotificationChannels";
  private static final String CHANNEL_GROUPS_CACHE_API = "getNotificationChannelGroups";
  /** PreferencesHelper.NOTIFICATION_CHANNEL_COUNT_LIMIT, NOTIFICATION_CHANNEL_GROUP_COUNT_LIMIT. */
  private static final int NOTIFICATION_CHANNEL_COUNT_LIMIT = 5000;
  private static final int NOTIFICATION_CHANNEL_GROUP_COUNT_LIMIT = 6000;
  /** NotificationManager.IMPORTANCE_NONE, IMPORTANCE_MAX, IMPORTANCE_UNSPECIFIED. */
  private static final int IMPORTANCE_NONE = 0;
  private static final int IMPORTANCE_MAX = 5;
  private static final int IMPORTANCE_UNSPECIFIED = -1000;
  /** Notification.PRIORITY_DEFAULT, PRIORITY_MAX; NotificationManager.VISIBILITY_NO_OVERRIDE. */
  private static final int PRIORITY_DEFAULT = 0;
  private static final int PRIORITY_MAX = 2;
  private static final int VISIBILITY_NO_OVERRIDE = -1000;
  /** Notification.VISIBILITY_PUBLIC; NotificationChannel.DEFAULT_ALLOW_BUBBLE. */
  private static final int VISIBILITY_PUBLIC = 1;
  private static final int DEFAULT_ALLOW_BUBBLE = -1;
  /** Build.VERSION_CODES.O. */
  private static final int O = 26;

  /** PreferencesHelper.PackagePreferences, with its defaults (DEFAULT_IMPORTANCE…). */
  private static final class PackagePreferences {
    final int importance = IMPORTANCE_UNSPECIFIED;
    final int priority = PRIORITY_DEFAULT;
    final int visibility = VISIBILITY_NO_OVERRIDE;
    final boolean showBadge = true;
    final Map<String, NotificationChannel> channels = new LinkedHashMap<>();
    final Map<String, NotificationChannelGroup> groups = new LinkedHashMap<>();
    /** PackagePreferences.delegate: who may post for this package (Delegate: package, uid, mEnabled). */
    String delegate;
    int delegateUid;
    boolean delegateEnabled;
  }

  /** PreferencesHelper.setNotificationDelegate: who gets which channels changes with it. */
  synchronized void setNotificationDelegate(String pkg, int uid, String delegate, int delegateUid) {
    PackagePreferences r = preferences(pkg, uid);
    r.delegate = delegate;
    r.delegateUid = delegateUid;
    r.delegateEnabled = true;
    SystemCaches.invalidate(CHANNELS_CACHE_API);
  }

  synchronized void revokeNotificationDelegate(String pkg, int uid) {
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    if (r != null) r.delegateEnabled = false;
    SystemCaches.invalidate(CHANNELS_CACHE_API);
  }

  synchronized String getNotificationDelegate(String pkg, int uid) {
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    return r == null || !r.delegateEnabled ? null : r.delegate;
  }

  synchronized boolean isDelegateAllowed(String sourcePkg, int sourceUid, String pkg, int uid) {
    PackagePreferences r = preferences.get(sourcePkg + "|" + sourceUid);
    return r != null && r.delegateEnabled && pkg != null && uid != -1 && pkg.equals(r.delegate) && uid == r.delegateUid;
  }

  /** PreferencesHelper.getNotificationChannelGroupsWithoutChannels. */
  synchronized List<NotificationChannelGroup> getGroups(String pkg, int uid) {
    List<NotificationChannelGroup> out = new ArrayList<>();
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    if (r != null) for (NotificationChannelGroup g : r.groups.values()) out.add(g.clone());
    return out;
  }

  /** PreferencesHelper.getNotificationChannelGroups with Params.forAllGroups: the groups and their channels. */
  synchronized List<?> getGroupsWithChannels(String pkg, int uid) {
    Map<String, NotificationChannelGroup> groups = new LinkedHashMap<>();
    for (NotificationChannelGroup g : getGroups(pkg, uid)) groups.put(g.getId(), g);
    if (!preferences.containsKey(pkg + "|" + uid)) return new ArrayList<>();
    Class<?> helper = aa.host.Reflect.type("com.android.internal.notification.NotificationChannelGroupsHelper");
    Class<?> params = aa.host.Reflect.type("com.android.internal.notification.NotificationChannelGroupsHelper$Params");
    return (List<?>) aa.host.Reflect.callStatic(helper, "getGroupsWithChannels",
        getNotificationChannels(pkg, uid, true), groups, aa.host.Reflect.callStatic(params, "forAllGroups"));
  }

  private final Map<String, PackagePreferences> preferences = new LinkedHashMap<>();
  private final PackageService packages;

  NotificationChannels(PackageService packages) {
    this.packages = packages;
  }

  /** PreferencesHelper.onPackagesChanged: those of a package that left. */
  synchronized void forget(String pkg, int uid) {
    if (preferences.remove(pkg + "|" + uid) != null) SystemCaches.invalidate(CHANNELS_CACHE_API);
  }

  /** getOrCreatePackagePreferencesLocked: created with the default channel when needed. */
  private PackagePreferences preferences(String pkg, int uid) {
    Objects.requireNonNull(pkg);
    String key = pkg + "|" + uid;
    PackagePreferences r = preferences.get(key);
    if (r == null) {
      r = new PackagePreferences();
      createDefaultChannelIfNeeded(r, pkg);
      preferences.put(key, r);
      SystemCaches.invalidate(CHANNELS_CACHE_API);
    }
    return r;
  }

  /** createDefaultChannelIfNeededLocked: only applications targeting an API below 26 have it. */
  private void createDefaultChannelIfNeeded(PackagePreferences r, String pkg) {
    if (packages.getTargetSdkVersion(pkg) >= O) {
      return;
    }
    Resources res = Resources.getSystem();
    String label = res.getString(res.getIdentifier("default_notification_channel_label", "string", "android"));
    NotificationChannel channel = new NotificationChannel(DEFAULT_CHANNEL_ID, label, r.importance);
    channel.setBypassDnd(r.priority == PRIORITY_MAX);
    channel.setLockscreenVisibility(r.visibility);
    r.channels.put(DEFAULT_CHANNEL_ID, channel);
  }

  /** PreferencesHelper.createNotificationChannel, from the application (fromTargetApp), without DND access. */
  synchronized boolean createNotificationChannel(String pkg, int uid, NotificationChannel requested) {
    Objects.requireNonNull(pkg);
    Objects.requireNonNull(requested);
    Objects.requireNonNull(requested.getId());
    CharSequence name = requested.getName();
    if (name == null || name.length() == 0) {
      throw new IllegalArgumentException();
    }
    if (requested.getImportance() < IMPORTANCE_NONE || requested.getImportance() > IMPORTANCE_MAX) {
      throw new IllegalArgumentException("Invalid importance level");
    }
    NotificationChannel channel = requested.copy(); // the service's own object, as after unparceling
    PackagePreferences r = preferences(pkg, uid);
    if (channel.getGroup() != null && !r.groups.containsKey(channel.getGroup())) {
      throw new IllegalArgumentException("NotificationChannelGroup doesn't exist");
    }
    if (DEFAULT_CHANNEL_ID.equals(channel.getId())) {
      throw new IllegalArgumentException("Reserved id");
    }
    if (channel.isBundleChannel()) {
      return false; // only the system and the user change bundle channels
    }
    boolean changed = false;
    NotificationChannel existing = r.channels.get(channel.getId());
    if (existing != null) {
      if (existing.isDeleted()) {
        existing.setDeleted(false);
        existing.setDeletedTimeMs(-1);
        changed = true;
      }
      if (!Objects.equals(channel.getName().toString(), existing.getName().toString())) {
        existing.setName(channel.getName().toString());
        changed = true;
      }
      if (!Objects.equals(channel.getDescription(), existing.getDescription())) {
        existing.setDescription(channel.getDescription());
        changed = true;
      }
      if (channel.isBlockable() != existing.isBlockable()) {
        existing.setBlockable(channel.isBlockable());
        changed = true;
      }
      if (channel.getGroup() != null && existing.getGroup() == null) {
        existing.setGroup(channel.getGroup());
        changed = true;
      }
      // An application may lower the importance while the user has not touched the channel.
      if (existing.getUserLockedFields() == 0 && channel.getImportance() < existing.getImportance()) {
        existing.setImportance(channel.getImportance());
        changed = true;
      }
      if (existing.getOriginalImportance() == IMPORTANCE_UNSPECIFIED) {
        existing.setOriginalImportance(channel.getImportance());
        changed = true;
      }
    } else {
      if (r.channels.size() >= NOTIFICATION_CHANNEL_COUNT_LIMIT) {
        throw new IllegalStateException("Limit exceed; cannot create more channels");
      }
      changed = true;
      // Reset what applications may not set.
      channel.setBypassDnd(r.priority == PRIORITY_MAX);
      channel.setLockscreenVisibility(r.visibility);
      channel.setAllowBubbles(DEFAULT_ALLOW_BUBBLE);
      channel.setImportantConversation(false);
      channel.unlockFields(channel.getUserLockedFields());
      channel.setImportanceLockedByCriticalDeviceFunction(false);
      if (channel.getLockscreenVisibility() == VISIBILITY_PUBLIC) {
        channel.setLockscreenVisibility(VISIBILITY_NO_OVERRIDE); // Ranking.VISIBILITY_NO_OVERRIDE
      }
      if (!r.showBadge) {
        channel.setShowBadge(false);
      }
      channel.setOriginalImportance(channel.getImportance());
      if (channel.getParentChannelId() != null && !r.channels.containsKey(channel.getParentChannelId())) {
        throw new IllegalArgumentException("Tried to create a conversation channel without a preexisting parent");
      }
      r.channels.put(channel.getId(), channel);
    }
    if (changed) {
      SystemCaches.invalidate(CHANNELS_CACHE_API);
    }
    return changed;
  }

  /** PreferencesHelper.createNotificationChannelGroup, from the application. */
  synchronized void createNotificationChannelGroup(String pkg, int uid, NotificationChannelGroup requested) {
    Objects.requireNonNull(pkg);
    Objects.requireNonNull(requested);
    Objects.requireNonNull(requested.getId());
    CharSequence name = requested.getName();
    if (name == null || name.length() == 0) {
      throw new IllegalArgumentException("group.getName() can't be empty");
    }
    NotificationChannelGroup group = requested.clone();
    PackagePreferences r = preferences(pkg, uid);
    if (r.groups.size() >= NOTIFICATION_CHANNEL_GROUP_COUNT_LIMIT) {
      throw new IllegalStateException("Limit exceed; cannot create more groups");
    }
    group.setBlocked(false);
    NotificationChannelGroup old = r.groups.get(group.getId());
    if (old != null) {
      group.setChannels(old.getChannels());
      group.setBlocked(old.isBlocked());
      group.unlockFields(group.getUserLockedFields());
      group.lockFields(old.getUserLockedFields());
    }
    boolean changed = !group.equals(old);
    r.groups.put(group.getId(), group);
    if (changed) {
      SystemCaches.invalidate(CHANNEL_GROUPS_CACHE_API);
    }
  }

  /** PreferencesHelper.getNotificationChannels: copies, deleted ones left out on request. */
  synchronized List<NotificationChannel> getNotificationChannels(String pkg, int uid, boolean includeDeleted) {
    List<NotificationChannel> out = new ArrayList<>();
    if (uid == -1) return out; // Process.INVALID_UID
    for (NotificationChannel nc : preferences(pkg, uid).channels.values()) {
      if (includeDeleted || !nc.isDeleted()) out.add(nc.copy());
    }
    return out;
  }

  /** PreferencesHelper.getConversationNotificationChannel. */
  synchronized NotificationChannel getConversationNotificationChannel(String pkg, int uid, String channelId,
      String conversationId, boolean returnParentIfNoConversationChannel, boolean includeDeleted) {
    Objects.requireNonNull(pkg);
    if (uid == -1) return null;
    PackagePreferences r = preferences(pkg, uid);
    if (channelId == null) channelId = DEFAULT_CHANNEL_ID;
    NotificationChannel channel = null;
    if (conversationId != null) {
      for (NotificationChannel nc : r.channels.values()) {
        if (conversationId.equals(nc.getConversationId()) && channelId.equals(nc.getParentChannelId())
            && (includeDeleted || !nc.isDeleted())) {
          channel = nc;
          break;
        }
      }
    }
    if (channel == null && returnParentIfNoConversationChannel) {
      NotificationChannel nc = r.channels.get(channelId);
      if (nc != null && (includeDeleted || !nc.isDeleted())) return nc.copy();
    }
    return channel == null ? null : channel.copy();
  }

  /**
   * The channels of a group, by id (NotificationManagerService.deleteNotificationChannelGroup
   * deletes each of them before the group).
   */
  synchronized List<String> channelsOfGroup(String pkg, int uid, String groupId) {
    List<String> out = new ArrayList<>();
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    if (r == null || groupId == null) return out;
    for (NotificationChannel nc : r.channels.values()) {
      if (groupId.equals(nc.getGroup()) && !nc.isDeleted()) out.add(nc.getId());
    }
    return out;
  }

  /** PreferencesHelper.deleteNotificationChannelGroup: the group is removed. */
  synchronized void deleteNotificationChannelGroup(String pkg, int uid, String groupId) {
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    if (r == null || groupId == null || r.groups.remove(groupId) == null) return;
    SystemCaches.invalidate(CHANNEL_GROUPS_CACHE_API);
  }

  /** PreferencesHelper.deleteNotificationChannel: the channel is marked deleted, not removed. */
  synchronized boolean deleteNotificationChannel(String pkg, int uid, String channelId) {
    PackagePreferences r = preferences.get(pkg + "|" + uid);
    if (r == null) return false;
    NotificationChannel channel = r.channels.get(channelId);
    if (channel == null || channel.isDeleted()) return false;
    channel.setDeleted(true);
    channel.setDeletedTimeMs(System.currentTimeMillis());
    SystemCaches.invalidate(CHANNELS_CACHE_API);
    return true;
  }
}
