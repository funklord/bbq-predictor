package se.vibes.bbq_predictor;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.appwidget.AppWidgetManager;
import android.appwidget.AppWidgetProvider;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.ConnectivityManager;
import android.net.NetworkInfo;
import android.net.Uri;
import android.os.Bundle;
import android.os.PowerManager;
import android.provider.Settings;
import android.text.format.DateUtils;
import android.widget.RemoteViews;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;

/*
 * The home-screen widget (project.md sec 16).
 *
 * It draws a picture the APPLICATION rendered, and does not render one
 * itself. The graph is Qt drawing a composite of four bands with the
 * project's own palette and interpolation; reimplementing any of that
 * in Java would be a second renderer to keep in step, and the two would
 * disagree the first time either changed.
 *
 * So the contract is a file. The application writes widget.png beside
 * its archive whenever a fetch settles, and tells this class it has.
 * The widget reads it.
 *
 * WHICH MEANS THE PICTURE CAN BE OLD, and that is the whole of what
 * this class has to get right. A stale forecast that looks current is
 * worse than no widget: somebody lights a fire on it. The file's own
 * modification time is the age, and past a threshold it is said, in
 * words, over the picture.
 *
 * AND THE TIME OF THE PICTURE ALWAYS STANDS BESIDE IT, because an age
 * needs somebody to count it: in power saving Android holds back the
 * fetch, its network and drawAgain()'s alarm alike, and "Mon 20:40" is
 * as true then as when it was written (project.md sec 16.136).
 */
public class GraphWidget extends AppWidgetProvider {

	/* Where the application agrees to leave the picture. */
	private static final String PICTURE = "widget.png";

	/*
	 * The reading the picture shows, as text, written beside it by
	 * widget_picture.cpp under the same agreement as PICTURE. A screen
	 * reader cannot read digits out of an image (sec 16.126).
	 */
	private static final String READING = "widget-reading.txt";

	/*
	 * Beyond this the age is stated on the widget.
	 *
	 * Twenty minutes because a station reports about every five and the
	 * application refreshes on that cadence, so three missed rounds is
	 * the first point at which the picture is telling somebody about a
	 * sky that has moved on.
	 */
	private static final long STALE_MS = 20L * 60L * 1000L;

	/* The age line's colours: plain while the picture is current. */
	private static final int FRESH_INK = 0xffe8eaed;
	private static final int STALE_INK = 0xffffd400;

	/* The shortest window Android gives an alarm that is not exact. */
	private static final long WINDOW_MS = 10L * 60L * 1000L;

	static File pictureFile(Context context) {
		/*
		 * Qt's AppDataLocation is files/ under the private data
		 * directory, which is what getFilesDir() returns. Named here
		 * once rather than at both ends: the C++ side derives the same
		 * path from QStandardPaths, and if those two ever disagree the
		 * widget shows the empty state rather than a wrong picture.
		 */
		return new File(context.getFilesDir(), PICTURE);
	}

	/*
	 * Whether anybody has actually put one of these on a home screen.
	 *
	 * Asked BEFORE the picture is drawn (project.md sec 16.21). Drawing
	 * it costs a full render of the graph at twice widget size and a
	 * file of some 120 kB, on every fetch, for the life of the applet
	 * -- and until this was asked, all of that happened whether or not
	 * a widget existed to read it. refresh() below has always checked,
	 * and checking after the work is done saves only the broadcast.
	 */
	public static boolean anyPlaced(Context context) {
		/*
		 * NOT KNOWING ANSWERS YES.
		 *
		 * The only case that may skip the drawing is a definite "no
		 * widgets": a null context or manager means the question could
		 * not be put, and declining on that would leave somebody who
		 * had added the widget looking at its empty state for ever,
		 * with nothing to say why.
		 *
		 * The costs are not equal. Guessing yes wastes a render every
		 * five minutes while the applet is open; guessing no breaks the
		 * feature silently, and silently is the half that matters.
		 * Same asymmetry, and the same answer, as the backfill's
		 * "not knowing means ask" in sec 15.7.1.
		 */
		if (context == null) {
			return true;
		}

		AppWidgetManager manager = AppWidgetManager.getInstance(context);
		if (manager == null) {
			return true;
		}

		int[] ids = manager.getAppWidgetIds(
		        new ComponentName(context, GraphWidget.class));

		/* A null array is the question failing, not an answer. */
		return ids == null || ids.length > 0;
	}

	/*
	 * Whether power saving is holding this package's background work back
	 * while a widget waits for it (project.md sec 17.11). "Unrestricted"
	 * under the app's battery setting is what the second question asks.
	 *
	 * Only a definite yes: unlike anyPlaced, a wrong one puts a complaint
	 * on somebody's screen.
	 */
	public static boolean heldBack(Context context) {
		if (context == null) {
			return false;
		}
		PowerManager power =
		        (PowerManager) context.getSystemService(Context.POWER_SERVICE);
		return power != null && power.isPowerSaveMode()
		        && !power.isIgnoringBatteryOptimizations(context.getPackageName())
		        && anyPlaced(context);
	}

	/*
	 * Whether Android is keeping the network from this app while the phone
	 * has one (project.md sec 16.138): a per-app "Mobile data" switch, the
	 * battery mode, data saver. 1 on mobile data, 2 on another network,
	 * 0 when it is not, or when that cannot be told.
	 *
	 * NetworkInfo is deprecated, and it is still where Android says
	 * BLOCKED for the asking app: getActiveNetwork() answers null for a
	 * blocked app, which reads the same as no network at all.
	 */
	@SuppressWarnings("deprecation")
	public static int networkBlocked(Context context) {
		if (context == null) {
			return 0;
		}
		ConnectivityManager connectivity = (ConnectivityManager)
		        context.getSystemService(Context.CONNECTIVITY_SERVICE);
		if (connectivity == null) {
			return 0;
		}
		NetworkInfo info = connectivity.getActiveNetworkInfo();
		if (info == null || info.getDetailedState() != NetworkInfo.DetailedState.BLOCKED) {
			return 0;
		}
		return info.getType() == ConnectivityManager.TYPE_MOBILE ? 1 : 2;
	}

	/* This app's page in Android's settings, where Battery is. */
	public static void openSettings(Context context) {
		Intent intent = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
		        Uri.fromParts("package", context.getPackageName(), null));
		intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
		context.startActivity(intent);
	}

	/*
	 * How wide and tall the placed widget actually is, in dp, or 0 when
	 * that cannot be told (project.md sec 16.33).
	 *
	 * The picture used to be drawn at a fixed 1000 by 440 on the
	 * reasoning that a launcher would scale it UP. This launcher scales
	 * it DOWN: the widget is 337 by 208 dp on the cover screen, so
	 * every glyph was minified and the readout, the caption and the
	 * axis labels were smears.
	 *
	 * dp rather than pixels because Qt's logical pixel is a dp here, so
	 * a graph resized to these and grabbed at the device ratio comes
	 * out at the widget's real pixel size, and the text is drawn at the
	 * size it was designed at.
	 *
	 * THE BOX FOR THE CURRENT ORIENTATION. Android reports a RANGE, not
	 * a size: a widget is one shape in portrait and another in
	 * landscape, and the host describes both at once. The convention is
	 * that portrait is MIN_WIDTH by MAX_HEIGHT and landscape is
	 * MAX_WIDTH by MIN_HEIGHT -- so picking the pair that matches the
	 * orientation gives the box exactly, and the picture fills it with
	 * no letterbox and no magnification.
	 *
	 * ================= WHAT IS NOT VERIFIED HERE =================
	 *
	 * THE MAPPING IS CONVENTION, NOT MEASUREMENT. No host available to
	 * this project reports a range at all: this launcher answers min
	 * and max equal at 337 by 208 dp and KEEPS THEM EQUAL THROUGH A
	 * FORCED ROTATION, because the cover screen's home is pinned to
	 * portrait. The experiment that would have confirmed which bound
	 * belongs to which orientation is the one that came back unchanged,
	 * so the branch below has never been taken with the two bounds
	 * differing, by anybody, on any device this tree has seen.
	 *
	 * THE ORIENTATION IS THIS PROCESS'S, NOT THE HOST'S. It comes from
	 * the application's own Configuration, and the launcher hosting the
	 * widget is a different process that can be in a different
	 * orientation -- on a foldable with the widget on the cover screen
	 * and the application open on the inner one, they are not even the
	 * same display. Where they disagree this picks the wrong pair and
	 * the picture is letterboxed, which is the failure the previous
	 * version could not have.
	 *
	 * WHY IT IS SAFE ANYWAY: where the two bounds are equal -- every
	 * host this project has met -- both branches and the fallback
	 * return the same number, so none of the above can bite. And the
	 * fallback is the previous behaviour, the larger of the two, which
	 * can be too big and never too small: too small magnifies and loses
	 * the sharpness sec 16.22 was about, while too large only shrinks.
	 *
	 * =============================================================
	 *
	 * Kept because the copyright holder asked for it with the
	 * limitation marked (sec 16.34). Read the block above before
	 * trusting this on a host that reports a range.
	 */
	public static int wantedWidth(Context context) {
		return forOrientation(
		        context, AppWidgetManager.OPTION_APPWIDGET_MIN_WIDTH,
		        AppWidgetManager.OPTION_APPWIDGET_MAX_WIDTH);
	}

	public static int wantedHeight(Context context) {
		return forOrientation(
		        context, AppWidgetManager.OPTION_APPWIDGET_MAX_HEIGHT,
		        AppWidgetManager.OPTION_APPWIDGET_MIN_HEIGHT);
	}

	/*
	 * The bound belonging to the orientation we are in, or the larger
	 * of the two when that cannot be told.
	 *
	 * `portrait` and `landscape` are the option keys, not values: which
	 * bound is which differs between width and height, so the callers
	 * name them rather than this function guessing.
	 */
	private static int forOrientation(Context context, String portrait,
	                                  String landscape) {
		final int wide = option(context, landscape);
		final int tall = option(context, portrait);

		/*
		 * Equal bounds are the case every host here produces, and the
		 * answer is the same whichever way this goes. Returning early
		 * says so, and keeps the orientation lookup off the path that
		 * actually runs.
		 */
		if (wide == tall) {
			return tall;
		}

		final int facing = context.getResources().getConfiguration().orientation;

		if (facing == Configuration.ORIENTATION_PORTRAIT && tall > 0) {
			return tall;
		}
		if (facing == Configuration.ORIENTATION_LANDSCAPE && wide > 0) {
			return wide;
		}

		/* Undefined, or a bound the host declined to give. Too large
		 * only shrinks; too small magnifies. */
		return Math.max(wide, tall);
	}

	private static int option(Context context, String key) {
		if (context == null) {
			return 0;
		}

		AppWidgetManager manager = AppWidgetManager.getInstance(context);
		if (manager == null) {
			return 0;
		}

		int[] ids = manager.getAppWidgetIds(
		        new ComponentName(context, GraphWidget.class));
		if (ids == null || ids.length == 0) {
			return 0;
		}

		/*
		 * The first one. More than one placed widget is possible and
		 * they may differ; drawing for the first is a choice rather
		 * than an oversight, and the alternative -- a picture each --
		 * is a render apiece every five minutes for a case nobody has
		 * yet had.
		 */
		Bundle options = manager.getAppWidgetOptions(ids[0]);
		return options == null ? 0 : options.getInt(key, 0);
	}

	/*
	 * Called from C++ when a fresh picture has been written. Without
	 * this the widget would only change when Android felt like asking,
	 * which it does at most every thirty minutes and not at all while
	 * the device is idle.
	 */
	public static void refresh(Context context) {
		if (context == null) {
			return;
		}

		AppWidgetManager manager = AppWidgetManager.getInstance(context);
		ComponentName self = new ComponentName(context, GraphWidget.class);
		int[] ids = manager.getAppWidgetIds(self);

		if (ids == null || ids.length == 0) {
			return;
		}

		context.sendBroadcast(update(context, ids));
	}

	private static Intent update(Context context, int[] ids) {
		Intent intent = new Intent(context, GraphWidget.class);
		intent.setAction(AppWidgetManager.ACTION_APPWIDGET_UPDATE);
		intent.putExtra(AppWidgetManager.EXTRA_APPWIDGET_IDS, ids);
		return intent;
	}

	/*
	 * Draw again when the age has something new to say (project.md sec
	 * 16.136).
	 *
	 * The age is worked out when the widget is drawn, and a fresh picture
	 * has none to show. With no network there is no fetch and so no next
	 * drawing: the last reading stood as the present one for as long as
	 * the phone was offline.
	 *
	 * NOT A WAKING ALARM. One due while the phone sleeps comes when it
	 * next wakes, which is when somebody could be looking. A fetch in
	 * the meantime draws, and its alarm replaces this one.
	 */
	private static void drawAgain(Context context, int[] ids) {
		AlarmManager alarms =
		        (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
		final long drawn = pictureFile(context).lastModified();
		if (alarms == null || drawn == 0) {
			return;
		}

		final long now = System.currentTimeMillis();
		final long age = Math.max(0, now - drawn);
		final long wait = age < STALE_MS ? STALE_MS - age + 1000L
		                                 : Math.max(WINDOW_MS, age / 4);
		alarms.setWindow(AlarmManager.RTC, now + wait, WINDOW_MS,
		        PendingIntent.getBroadcast(context, 0, update(context, ids),
		                PendingIntent.FLAG_UPDATE_CURRENT
		                        | PendingIntent.FLAG_IMMUTABLE));
	}

	@Override
	public void onUpdate(Context context, AppWidgetManager manager,
	                     int[] ids) {
		FetchJobService.scheduleIfMissing(context);

		for (int id : ids) {
			draw(context, manager, id);
		}
		drawAgain(context, ids);
	}

	/*
	 * Somebody dragged the widget's handles (project.md sec 16.24).
	 *
	 * Redrawn immediately so the host rebinds the views at the new
	 * shape. The PICTURE is still the old size until the application
	 * next renders one -- it is the app that draws, and it may not be
	 * running -- so the launcher scales what is there for a few minutes
	 * and then gets one made for the new size.
	 *
	 * Left deliberately at that rather than starting a fetch here. A
	 * resize is a gesture somebody can repeat a dozen times while they
	 * settle on a size, and a network round trip per drag is a poor
	 * trade for being sharp a few minutes sooner.
	 */
	@Override
	public void onAppWidgetOptionsChanged(Context context,
	                                      AppWidgetManager manager, int id,
	                                      Bundle options) {
		super.onAppWidgetOptionsChanged(context, manager, id, options);
		draw(context, manager, id);
	}

	/* The reading beside the picture, or null when there is none to say. */
	private static String reading(Context context) {
		File file = new File(context.getFilesDir(), READING);
		if (!file.isFile() || file.length() > 64) {
			return null;
		}
		try (BufferedReader in = new BufferedReader(new FileReader(file))) {
			String line = in.readLine();
			return line == null || line.trim().isEmpty() ? null : line.trim();
		} catch (IOException e) {
			return null;
		}
	}

	private void draw(Context context, AppWidgetManager manager, int id) {
		RemoteViews views =
		        new RemoteViews(context.getPackageName(), R.layout.bbq_widget);

		/*
		 * Tapping opens the application. A widget that does nothing
		 * when touched reads as broken, and the thing somebody wants
		 * after glancing at a forecast is the forecast.
		 */
		Intent open = context.getPackageManager()
		        .getLaunchIntentForPackage(context.getPackageName());
		if (open != null) {
			views.setOnClickPendingIntent(
			        R.id.bbq_widget_graph,
			        PendingIntent.getActivity(context, 0, open,
			                PendingIntent.FLAG_UPDATE_CURRENT
			                        | PendingIntent.FLAG_IMMUTABLE));
		}

		File picture = pictureFile(context);
		Bitmap drawn = picture.isFile()
		        ? BitmapFactory.decodeFile(picture.getAbsolutePath())
		        : null;

		if (drawn == null) {
			/*
			 * No picture, or one that will not decode -- a half-written
			 * file being the obvious way to get the second. Say so
			 * rather than showing an empty frame, which reads as a
			 * broken widget instead of one waiting for its first run.
			 */
			views.setViewVisibility(R.id.bbq_widget_graph, android.view.View.GONE);
			views.setViewVisibility(R.id.bbq_widget_empty, android.view.View.VISIBLE);
			views.setViewVisibility(R.id.bbq_widget_age, android.view.View.GONE);
			manager.updateAppWidget(id, views);
			return;
		}

		views.setViewVisibility(R.id.bbq_widget_graph, android.view.View.VISIBLE);
		views.setViewVisibility(R.id.bbq_widget_empty, android.view.View.GONE);
		views.setImageViewBitmap(R.id.bbq_widget_graph, drawn);

		/*
		 * SAID, NOT ONLY DRAWN. The layout's description named the kind
		 * of picture and never the number in it, which is the widget's
		 * whole content -- so TalkBack said "temperature and rain
		 * forecast graph" and nothing a glance would have told anybody.
		 * Without a reading the layout's own description stands.
		 */
		String reading = reading(context);
		if (reading != null) {
			views.setContentDescription(
			        R.id.bbq_widget_graph,
			        context.getString(R.string.bbq_widget_graph_reading, reading));
		}

		final long age = System.currentTimeMillis() - picture.lastModified();
		final boolean stale = age > STALE_MS;
		final String when = DateUtils.formatDateTime(
		        context, picture.lastModified(),
		        DateUtils.FORMAT_SHOW_TIME | DateUtils.FORMAT_SHOW_WEEKDAY
		                | DateUtils.FORMAT_ABBREV_WEEKDAY);
		views.setViewVisibility(R.id.bbq_widget_age, android.view.View.VISIBLE);
		views.setTextViewText(R.id.bbq_widget_age,
		                      stale ? when + ", " + describe(age) : when);
		views.setTextColor(R.id.bbq_widget_age, stale ? STALE_INK : FRESH_INK);

		manager.updateAppWidget(id, views);
	}

	/*
	 * Said in the units somebody thinks in. "drawn 95 minutes ago" is a
	 * number to convert; "1 h 35 min old" is the answer.
	 */
	private static String describe(long age_ms) {
		final long minutes = age_ms / 60000L;

		if (minutes < 60) {
			return minutes + " min old";
		}

		final long hours = minutes / 60;
		if (hours < 48) {
			return hours + " h " + (minutes % 60) + " min old";
		}

		return (hours / 24) + " days old";
	}
}
