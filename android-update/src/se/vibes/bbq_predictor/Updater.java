package se.vibes.bbq_predictor;

import static tolk.tr.tr;

import android.Manifest;
import android.app.Activity;
import android.app.Application;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.job.JobInfo;
import android.app.job.JobParameters;
import android.app.job.JobScheduler;
import android.app.job.JobService;
import android.content.ComponentName;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.ConnectivityManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.OpenableColumns;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;

/*
 * The app kept current from the holder's web server (project.md sec
 * 11.20), after snurra's.
 *
 * In an updating build alone: this lies outside android/, and `make
 * android-update` copies it in with its manifest entries. Being a provider
 * it is started by Android with the app's process, so nothing else in the
 * program names it, and any other build has no trace of it.
 *
 * It looks a minute after the app is started, and then every six hours by
 * a job, since nobody keeps a weather app open for six hours. The job is
 * asked for only on a network that is not metered.
 *
 * What is fetched is read as Android would read it, and offered only where
 * it is this app, newer, and signed as this one is. Android's own check
 * does not see to that: an APK of another name it offers as a new app,
 * under our notification.
 */
public final class Updater extends ContentProvider {

	private static final String TAG = "bbq-predictor.update";
	private static final String CHANNEL = "updates";
	private static final String APK = "bbq-predictor.apk";
	private static final String APK_TYPE = "application/vnd.android.package-archive";
	private static final int NOTICE = 7106;
	/* FetchJobService has 1; the numbers are the app's, not the class's. */
	private static final int JOB_ID = 2;
	private static final long FIRST_MS = 60L * 1000;
	private static final long EVERY_MS = 6L * 60 * 60 * 1000;
	/*
	 * Where latest.txt could not be fetched. Android 16 cuts the network of
	 * an app that has left the screen, so one opened for less than a minute
	 * failed its first look (beerssh, 2026-12-21).
	 */
	private static final long AGAIN_MS = 15L * 60 * 1000;
	private static final int MOST_OFFER = 4096;

	private static volatile Updater here;

	private volatile Activity shown;   /* in sight, or none */
	private volatile String ready;     /* the version waiting to be installed */
	private boolean asked;
	private volatile boolean answered; /* by the server, since the process started */
	private String url;
	private String key;

	@Override
	public boolean onCreate() {
		final Context context = getContext();
		url = setting("url");
		key = setting("key");
		if (url == null || key == null) {
			Log.w(TAG, "no address or no key built in; no updates are looked for");
			return true;
		}
		here = this;

		if (context.getApplicationContext() instanceof Application) {
			((Application) context.getApplicationContext()).registerActivityLifecycleCallbacks(new Watch());
		} else {
			Log.w(TAG, "started without its application; an update is told of only where notices are allowed already");
		}
		schedule(context);

		final long started = SystemClock.elapsedRealtime();
		final Thread first = new Thread(() -> {
			long due = started + FIRST_MS;
			try {
				do {
					for (long left; (left = due - SystemClock.elapsedRealtime()) > 0;) {
						Thread.sleep(left);
					}
					due = SystemClock.elapsedRealtime() + AGAIN_MS;
					/* Android runs a job at once the first time it is asked for. */
				} while (!answered && !look());
			} catch (InterruptedException stopped) {
				return;
			}
		}, "update");
		first.setDaemon(true);
		first.start();
		return true;
	}

	private String setting(String name) {
		try {
			final Bundle meta = getContext().getPackageManager().getApplicationInfo(
			        getContext().getPackageName(), PackageManager.GET_META_DATA).metaData;
			final String value = meta == null ? null
			                                  : meta.getString("se.vibes.bbq_predictor.update_" + name);
			return value == null || value.isEmpty() ? null : value;
		} catch (PackageManager.NameNotFoundException none) {
			return null;
		}
	}

	/* Only where none is pending: asked for again at every start, its six
	 * hours would begin anew each time. Gone after a restart of the phone,
	 * until the widget or the person starts the app (sec 17.10). */
	private static void schedule(Context context) {
		final JobScheduler scheduler = context.getSystemService(JobScheduler.class);
		if (scheduler == null || scheduler.getPendingJob(JOB_ID) != null) {
			return;
		}
		final int made = scheduler.schedule(
		        new JobInfo.Builder(JOB_ID, new ComponentName(context, Job.class))
		                .setRequiredNetworkType(JobInfo.NETWORK_TYPE_UNMETERED)
		                .setPeriodic(EVERY_MS)
		                .setBackoffCriteria(AGAIN_MS, JobInfo.BACKOFF_POLICY_LINEAR)
		                .build());
		Log.i(TAG, made == JobScheduler.RESULT_SUCCESS
		                   ? "updates are looked for every six hours"
		                   : "Android refused the job that looks for updates every six hours");
	}

	public static final class Job extends JobService {
		@Override
		public boolean onStartJob(JobParameters parameters) {
			final Updater updater = here;
			if (updater == null) {
				return false;
			}
			new Thread(() -> {
				jobFinished(parameters, !updater.look());
			}, "update job").start();
			return true;
		}

		@Override
		public boolean onStopJob(JobParameters parameters) {
			Log.i(TAG, "the job looking for an update was stopped by the system; it is asked for again in 15 minutes");
			return true;
		}
	}

	/* One at a time: the first look and the job may come together, and
	 * both write the one file. False where the server did not answer, to be
	 * asked again sooner; what else goes wrong would only do so again. */
	private synchronized boolean look() {
		final byte[] said;
		try {
			said = fetch(new URL(url + "latest.txt"));
		} catch (IOException | RuntimeException why) {
			Log.i(TAG, "no answer from " + url + ": " + why + "; asked again in 15 minutes");
			return false;
		}
		answered = true;
		try {
			check(getContext(), said);
		} catch (IOException | GeneralSecurityException | PackageManager.NameNotFoundException
		         | RuntimeException why) {
			Log.i(TAG, "no update from " + url + ": " + why);
		}
		return true;
	}

	@SuppressWarnings("deprecation") /* signingInfo is empty for a file on Android 9 to 12 */
	private void check(Context context, byte[] said)
	        throws IOException, GeneralSecurityException, PackageManager.NameNotFoundException {
		final UpdateOffer offered =
		        UpdateOffer.read(said, key, context.getPackageName());
		final PackageInfo own = context.getPackageManager().getPackageInfo(
		        context.getPackageName(), PackageManager.GET_SIGNATURES);
		final File folder = folder(context);
		final File apk = new File(folder, APK);
		final File part = new File(folder, APK + ".part");

		part.delete();
		if (offered.code <= code(own)) {
			Log.i(TAG, "version " + offered.version + " is offered and " + own.versionName
			                   + " installed: nothing newer");
			apk.delete();
			ready = null;
			context.getSystemService(NotificationManager.class).cancel(NOTICE);
			return;
		}

		if (apk.length() != offered.size || !digest(apk).equals(offered.sha256)) {
			ready = null;
			apk.delete();
			final ConnectivityManager network = context.getSystemService(ConnectivityManager.class);
			if (network != null && network.isActiveNetworkMetered()) {
				Log.i(TAG, "version " + offered.version + " waits for a network that is not metered");
				return;
			}
			if (!folder.isDirectory() && !folder.mkdirs()) {
				throw new IOException("cannot make " + folder);
			}
			try {
				download(new URL(url + offered.apk), part, offered.size);
				if (!digest(part).equals(offered.sha256)) {
					throw new IOException(offered.apk + " is not the file latest.txt describes");
				}
				if (!part.renameTo(apk)) {
					throw new IOException("cannot move " + part + " to " + apk);
				}
			} finally {
				part.delete();
			}
		}

		final String wrong = wrong(context, apk, own, offered);
		if (wrong != null) {
			ready = null;
			apk.delete();
			Log.w(TAG, offered.apk + " is not offered, and deleted: " + wrong);
			return;
		}
		Log.i(TAG, "version " + offered.version + " is here and checked");
		ready = offered.version;

		final Activity now = shown;
		if (now != null) {
			now.runOnUiThread(() -> tell(now));
		} else {
			tell(context);
		}
	}

	/* Why an APK is not this app's update, or null. */
	@SuppressWarnings("deprecation")
	private static String wrong(Context context, File apk, PackageInfo own, UpdateOffer offered) {
		final PackageInfo got = context.getPackageManager().getPackageArchiveInfo(
		        apk.getPath(), PackageManager.GET_SIGNATURES);
		if (got == null) {
			return "Android cannot read it, or its signature";
		}
		if (!own.packageName.equals(got.packageName)) {
			return "it is " + got.packageName + ", another app";
		}
		if (code(got) != offered.code) {
			return "it is version code " + code(got) + " where " + offered.code + " was said";
		}
		if (code(got) <= code(own)) {
			return "it is no newer than the one installed";
		}
		if (got.signatures == null || got.signatures.length == 0) {
			return "it is not signed";
		}
		final Set<Signature> theirs = new HashSet<>(Arrays.asList(got.signatures));
		final Set<Signature> ours = new HashSet<>(Arrays.asList(own.signatures));
		return theirs.equals(ours) ? null : "it is signed with another key than this app";
	}

	@SuppressWarnings("deprecation")
	private static long code(PackageInfo of) {
		return Build.VERSION.SDK_INT >= Build.VERSION_CODES.P ? of.getLongVersionCode() : of.versionCode;
	}

	/* Not in what Android backs up: an APK there would be over the limit,
	 * and nothing at all would be kept. */
	private static File folder(Context context) {
		return new File(context.getNoBackupFilesDir(), "update");
	}

	private static HttpURLConnection open(URL from) throws IOException {
		final HttpURLConnection link = (HttpURLConnection) from.openConnection();
		link.setConnectTimeout(20000);
		link.setReadTimeout(60000);
		link.setUseCaches(false);
		link.setRequestProperty("User-Agent", "bbq-predictor-update");
		final int status = link.getResponseCode();
		if (status != HttpURLConnection.HTTP_OK) {
			link.disconnect();
			throw new IOException(from + " answered " + status);
		}
		return link;
	}

	private static byte[] fetch(URL from) throws IOException {
		final HttpURLConnection link = open(from);
		try (InputStream body = link.getInputStream()) {
			final ByteArrayOutputStream all = new ByteArrayOutputStream();
			final byte[] chunk = new byte[1024];
			for (int read; (read = body.read(chunk)) > 0;) {
				all.write(chunk, 0, read);
				if (all.size() > MOST_OFFER) {
					throw new IOException(from + " is too long");
				}
			}
			return all.toByteArray();
		} finally {
			link.disconnect();
		}
	}

	private static void download(URL from, File to, long size) throws IOException {
		final HttpURLConnection link = open(from);
		try (InputStream body = link.getInputStream(); FileOutputStream out = new FileOutputStream(to)) {
			final byte[] chunk = new byte[65536];
			long all = 0;
			for (int read; (read = body.read(chunk)) > 0;) {
				all += read;
				if (all > size) {
					throw new IOException(from + " is longer than latest.txt says");
				}
				out.write(chunk, 0, read);
			}
			if (all != size) {
				throw new IOException(from + " ended after " + all + " of " + size + " bytes");
			}
		} finally {
			link.disconnect();
		}
	}

	private static String digest(File of) throws IOException, GeneralSecurityException {
		final MessageDigest made = MessageDigest.getInstance("SHA-256");
		try (InputStream in = new FileInputStream(of)) {
			final byte[] chunk = new byte[65536];
			for (int read; (read = in.read(chunk)) > 0;) {
				made.update(chunk, 0, read);
			}
		}
		final StringBuilder text = new StringBuilder();
		for (byte one : made.digest()) {
			text.append(String.format("%02x", one & 0xff));
		}
		return text.toString();
	}

	/* The notice, whose tap opens Android's installer. Where notices are not
	 * allowed yet that is asked, once a start and only with the app in
	 * sight, since Android asks nobody from the background. */
	private void tell(Context context) {
		final String version = ready;
		if (version == null) {
			return;
		}
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
		    && context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
		               != PackageManager.PERMISSION_GRANTED) {
			if (context instanceof Activity && !asked) {
				asked = true;
				Log.i(TAG, "version " + version + " waits for notices to be allowed; asking");
				((Activity) context).requestPermissions(
				        new String[] {Manifest.permission.POST_NOTIFICATIONS}, NOTICE);
			} else {
				Log.i(TAG, "version " + version + " is not told of: notices are not allowed");
			}
			return;
		}

		final NotificationManager notices = context.getSystemService(NotificationManager.class);
		notices.createNotificationChannel(new NotificationChannel(
		        CHANNEL, tr("Updates"), NotificationManager.IMPORTANCE_DEFAULT));
		/* The installer afresh: left at its "App installed" by somebody who
		 * pressed neither Done nor Open, it came back with that for the next
		 * update, and installed nothing. */
		final Intent install =
		        new Intent(Intent.ACTION_VIEW)
		                .setDataAndType(Uri.parse("content://se.vibes.bbq_predictor.update/" + APK), APK_TYPE)
		                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK
		                          | Intent.FLAG_ACTIVITY_CLEAR_TASK);
		/* Kept after a tap: an installer closed by mistake would leave
		 * nothing to tap for six hours. */
		notices.notify(NOTICE, new Notification.Builder(context, CHANNEL)
		        .setSmallIcon(android.R.drawable.stat_sys_download_done)
		        .setContentTitle(String.format(tr("bbq-predictor %1$s is ready"), version))
		        .setContentText(tr("Tap to install the update."))
		        .setContentIntent(PendingIntent.getActivity(context, 0, install,
		                PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT))
		        .setOnlyAlertOnce(true)
		        .build());
	}

	private final class Watch implements Application.ActivityLifecycleCallbacks {
		@Override public void onActivityResumed(Activity activity) {
			shown = activity;
			tell(activity);
		}
		@Override public void onActivityPaused(Activity activity) {
			if (shown == activity) {
				shown = null;
			}
		}
		@Override public void onActivityCreated(Activity activity, Bundle state) {}
		@Override public void onActivityStarted(Activity activity) {}
		@Override public void onActivityStopped(Activity activity) {}
		@Override public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
		@Override public void onActivityDestroyed(Activity activity) {}
	}

	/* The one file, read by Android's installer by the leave each tap gives. */
	private static boolean ours(Uri uri) {
		return ("/" + APK).equals(uri.getPath());
	}

	@Override
	public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
		if (!ours(uri) || !"r".equals(mode)) {
			throw new FileNotFoundException(uri.toString());
		}
		return ParcelFileDescriptor.open(
		        new File(folder(getContext()), APK), ParcelFileDescriptor.MODE_READ_ONLY);
	}

	@Override
	public String getType(Uri uri) {
		return ours(uri) ? APK_TYPE : null;
	}

	@Override
	public Cursor query(Uri uri, String[] columns, String where, String[] with, String order) {
		if (!ours(uri)) {
			return null;
		}
		final MatrixCursor row =
		        new MatrixCursor(new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE});
		row.addRow(new Object[] {APK, new File(folder(getContext()), APK).length()});
		return row;
	}

	@Override public Uri insert(Uri uri, ContentValues values) { return null; }
	@Override public int delete(Uri uri, String where, String[] with) { return 0; }
	@Override public int update(Uri uri, ContentValues values, String where, String[] with) { return 0; }
}
