package io.github.edo9300.edopro;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ComponentName;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.provider.DocumentsContract;
import android.util.Log;
import android.widget.Toast;
import android.widget.ProgressBar;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.annotation.RequiresApi;
import androidx.core.app.ActivityCompat;
import androidx.core.content.ContextCompat;
import androidx.documentfile.provider.DocumentFile;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.io.PrintWriter;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Objects;

import org.json.JSONArray;
import org.json.JSONObject;



public class MainActivity extends Activity {
	private final static boolean wantsScopedStorage = Build.VERSION.SDK_INT > Build.VERSION_CODES.Q;

	private final static int PERMISSIONS = 1;
	private static final String[] REQUIRED_SDK_PERMISSIONS = new String[]{Manifest.permission.WRITE_EXTERNAL_STORAGE};
	private static String working_directory;
	private static String data_directory;
	private static boolean changelog;
	private static ArrayList<String> parameter;

	final int COPY_ASSETS = 1;
	final int CHOOSE_WORKING_DIR = 2;
	final int CHOOSE_DATA_DIR = 3;
	final int REAUTHORIZE_DATA_DIR = 4;

	@RequiresApi(Build.VERSION_CODES.R)
	private void showFileManager() {
		final var EXTERNAL_STORAGE_PROVIDER_AUTHORITY = "com.android.externalstorage.documents";
		final var DOCUMENT_ID_PRIMARY = "primary";
		final var DOCUMENT_ID_PRIMARY_ANDROID_DATA = "primary:Android/data/" + getApplicationContext().getPackageName() + "/files/EDOPro";
		final var TREE_URI_PRIMARY_ANDROID = DocumentsContract.buildTreeDocumentUri(EXTERNAL_STORAGE_PROVIDER_AUTHORITY, DOCUMENT_ID_PRIMARY);
		final var DOCUMENT_URI_ANDROID_DATA = DocumentsContract.buildDocumentUriUsingTree(TREE_URI_PRIMARY_ANDROID, DOCUMENT_ID_PRIMARY_ANDROID_DATA);

		final var EDOPRO_PROVIDER_AUTHORITY = getApplicationContext().getPackageName() + ".document_provider";
		final var extDir = getExternalFilesDir("EDOPro");
		final var filePath = extDir != null ? extDir.getPath() : new File(getFilesDir(), "EDOPro").getPath();
		final var EDOPRO_TREE_URI_PRIMARY_ANDROID = DocumentsContract.buildTreeDocumentUri(EDOPRO_PROVIDER_AUTHORITY, filePath);
		final var EDOPRO_DOCUMENT_URI_ANDROID_DATA = DocumentsContract.buildDocumentUriUsingTree(EDOPRO_TREE_URI_PRIMARY_ANDROID, filePath);
		final var intents = Arrays.asList(new Intent()
						.setComponent(ComponentName.createRelative("com.google.android.documentsui", "com.android.documentsui.files.FilesActivity"))
						.setAction("android.intent.action.VIEW")
						.setData(EDOPRO_DOCUMENT_URI_ANDROID_DATA),
				new Intent().
						setComponent(ComponentName.createRelative("com.android.documentsui", ".files.FilesActivity"))
						.setAction("android.intent.action.VIEW")
						.setData(EDOPRO_DOCUMENT_URI_ANDROID_DATA),
				new Intent()
						.setComponent(ComponentName.createRelative("com.google.android.documentsui", "com.android.documentsui.files.FilesActivity"))
						.setAction("android.intent.action.VIEW")
						.setData(DOCUMENT_URI_ANDROID_DATA),
				new Intent().
						setComponent(ComponentName.createRelative("com.android.documentsui", ".files.FilesActivity"))
						.setAction("android.intent.action.VIEW")
						.setData(DOCUMENT_URI_ANDROID_DATA),
				new Intent("android.intent.action.VIEW")
						.setData(Uri.parse("content://com.android.externalstorage.documents/root/primary"))
		);

		for (final var intent : intents) {
			try {
				startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NO_ANIMATION));
				new Handler().postDelayed(this::finishAndRemoveTask, 600L);
				return;
			} catch (Exception ignored) {
			}
		}
		this.finishAndRemoveTask();
	}

	@Override
	public void onCreate(Bundle savedInstanceState) {
		CrashReporter.init(this);
		super.onCreate(savedInstanceState);
		var intent = getIntent();
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
			var extras = this.getIntent().getExtras();
			if (extras != null) {
				var manageString = extras.getString("manageFiles");
				if ("yes".equals(manageString)) {
					showFileManager();
					return;
				}
			}
		}
		parameter = new ArrayList<>();
		if (intent.getAction() != null
				&& intent.getAction().equals(Intent.ACTION_VIEW)) {
			Log.e("Edopro open file", "aa");
			if (!isTaskRoot()) {
				Log.e("Edopro open file", "bb");
				/* TODO: Send drop event */
				finish();
				return;
			}
			Uri data = intent.getData();
			if (data != null) {
				intent.setData(null);
				try {
					Log.e("Edopro", data.getPath());
					var path = FileUtil.getFullPathFromTreeUri(data, this);
					parameter.add(path);
					Log.e("Edopro", "parsed path: " + parameter);
				} catch (Exception e) {
					var path = data.getPath();
					parameter.add(path);
					Log.e("Edopro", "It was already a path: " + data.getPath());
				}
			}
		}
		if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
			if (wantsScopedStorage) {
				// we skip the permissions check as we need none
				getWorkingDirectory();
			} else {
				checkPermission();
			}
		} else {
			getWorkingDirectory();
		}
	}

	protected void checkPermission() {
		final List<String> missingPermissions = new ArrayList<>();
		// check required permission
		for (final String permission : REQUIRED_SDK_PERMISSIONS) {
			final var result = ContextCompat.checkSelfPermission(this, permission);
			if (result != PackageManager.PERMISSION_GRANTED) {
				missingPermissions.add(permission);
			}
		}
		if (!missingPermissions.isEmpty()) {
			// request permission
			final var permissions = missingPermissions.toArray(new String[0]);
			ActivityCompat.requestPermissions(this, permissions, PERMISSIONS);
		} else {
			final var grantResults = new int[REQUIRED_SDK_PERMISSIONS.length];
			Arrays.fill(grantResults, PackageManager.PERMISSION_GRANTED);
			onRequestPermissionsResult(PERMISSIONS, REQUIRED_SDK_PERMISSIONS,
					grantResults);
		}
	}

	@Override
	@SuppressWarnings("SwitchStatementWithTooFewBranches")
	public void onRequestPermissionsResult(int requestCode, @NonNull String[] permissions,
										   @NonNull int[] grantResults) {
		switch (requestCode) {
			case PERMISSIONS:
				for (int index = 0; index < permissions.length; index++) {
					if (grantResults[index] != PackageManager.PERMISSION_GRANTED) {
						// permission not granted - toast and exit
						Toast.makeText(this, getResources().getString(R.string.not_granted), Toast.LENGTH_LONG).show();
						finish();
						return;
					}
				}
				// permission were granted - run
				getWorkingDirectory();
				break;
		}
	}

	private static void deleteRecursive(File fileOrDirectory) {
		if (fileOrDirectory.isDirectory())
			for (File child : Objects.requireNonNull(fileOrDirectory.listFiles()))
				deleteRecursive(child);

		fileOrDirectory.delete();
	}

	@SuppressWarnings("ResultOfMethodCallIgnored")
	protected void onActivityResult(int requestCode, int resultCode, Intent data) {
		switch (requestCode) {
			case COPY_ASSETS: {
				File stringsCheck = new File(working_directory, "config/strings.conf");
				if (!stringsCheck.exists()) {
					Log.e("EDOPro", "AssetCopy finished without config/strings.conf, retrying...");
					Toast.makeText(this, "Reintentando extracción de archivos del juego...", Toast.LENGTH_SHORT).show();
					copyAssets(working_directory, false);
					break;
				}
				try {
					var file = new File(getFilesDir(), "assets_copied");
					if (file.exists() || file.createNewFile()) {
						var wr = new FileWriter(file);
						wr.write("" + BuildConfig.VERSION_CODE);
						wr.flush();
						wr.close();
					}
					if (wantsScopedStorage && data_directory != null && !data_directory.isEmpty()) {
						var decksFolder = new File(working_directory, "deck");
						if (decksFolder.isDirectory()) {
							var storage = new StorageOperations(this, data_directory);
							String dest_deck_dir = data_directory + "/deck";
							if (storage.contentUriCreateDirectory(dest_deck_dir)) {
								for (var child : Objects.requireNonNull(decksFolder.listFiles())) {
									storage.contentUriCopyFile(child, dest_deck_dir);
								}
							}
							deleteRecursive(decksFolder);
						}
					}
				} catch (Exception e) {
					Log.e("EDOPro", "error when creating assets_copied file: " + e.getMessage());
				}
				next();
				break;
			}
			case CHOOSE_WORKING_DIR: {
				if (resultCode == Activity.RESULT_CANCELED) {
					break;
				}
				if (Build.VERSION.SDK_INT < Build.VERSION_CODES.LOLLIPOP) {
					return;
				}
				var uri = data.getData();
				Log.i("EDOPro", "Result URI " + uri);
				var dest_dir = FileUtil.getFullPathFromTreeUri(uri, this);
				if (dest_dir == null) {
					Log.e("EDOPro", "returned URI is null");
					finish();
					break;
				}
				Log.i("EDOPro", "Parsed result URI " + dest_dir);
				if (dest_dir.startsWith("/storage/emulated/0"))
					setWorkingDir(dest_dir);
				else {
					var paths = getExternalFilesDirs("EDOPro");
					var dirs = dest_dir.split("/");
					var found = false;
					if (dirs.length > 2) {
						String storage = dirs[2];
						for (int i = 0; i < paths.length; i++) {
							Log.i("EDOPro", "Path " + i + " is: " + paths[i]);
							if (storage.equals(paths[i].getAbsolutePath().split("/")[2])) {
								Log.i("EDOPro", "path matching with " + dest_dir + " is: " + paths[i].getAbsolutePath());
								dest_dir = paths[i].getAbsolutePath();
								if (!paths[i].exists()) {
									paths[i].mkdirs();
								}
								found = true;
								break;
							}
						}
					}
					if (found) {
						Toast.makeText(this, String.format(getResources().getString(R.string.default_dir), dest_dir), Toast.LENGTH_LONG).show();
						final var cbdir = dest_dir;
						new AlertDialog.Builder(this)
								.setMessage(String.format(getResources().getString(R.string.default_path), dest_dir))
								.setCancelable(false)
								.setPositiveButton("OK", new DialogInterface.OnClickListener() {
									public void onClick(DialogInterface dialog, int id) {
										setWorkingDir(cbdir);
									}
								})
								.create().show();
					} else {
						Toast.makeText(this, getResources().getString(R.string.no_matching), Toast.LENGTH_LONG).show();
						Log.e("EDOPro", "couldn't find matching storage");
						finish();
					}
				}
				break;
			}
			case REAUTHORIZE_DATA_DIR:
			case CHOOSE_DATA_DIR: {
				if (!wantsScopedStorage) {
					return;
				}
				if (resultCode == Activity.RESULT_CANCELED) {
					break;
				}

				var uri = data.getData();

				getContentResolver().takePersistableUriPermission(
						uri,
						Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
				);

				Log.i("EDOPro", "Result URI " + uri);
				Log.i("EDOPro", "Parsed result URI " + DocumentFile.fromTreeUri(this, uri).getUri());
				setWorkingDir(working_directory, DocumentFile.fromTreeUri(this, uri).getUri().toString());
				break;
			}
		}
	}

	public void next() {
		// Actualizaciones remotas deshabilitadas hasta nueva orden: iniciar directo
		launchGame();
	}

	private void checkRemoteUpdates(final ProgressBar progressBar, final TextView statusText, final Runnable onComplete) {
		new Thread(new Runnable() {
			@Override
			public void run() {
				String errorMessage = null;
				try {
					runOnUiThread(new Runnable() {
						@Override
						public void run() {
							if (statusText != null) statusText.setText("Conectando con el servidor de Ani Dimension...");
							if (progressBar != null) progressBar.setIndeterminate(true);
						}
					});

					String apiUrl = "https://anidimension.online";
					String manifestUrl = apiUrl + "/api/updates/manifest?platform=android";
					URL url = new URL(manifestUrl);
					HttpURLConnection conn = null;
					try {
						conn = (HttpURLConnection) url.openConnection();
						conn.setConnectTimeout(10000);
						conn.setReadTimeout(20000);
						conn.setRequestMethod("GET");
						if (conn.getResponseCode() != 200) {
							throw new Exception("HTTP " + conn.getResponseCode());
						}
					} catch (Exception exFallback) {
						Log.w("AniDimensionUpdate", "Domain fallback: " + exFallback.getMessage());
						apiUrl = "http://66.92.168.136:8080";
						url = new URL(apiUrl + "/api/updates/manifest?platform=android");
						conn = (HttpURLConnection) url.openConnection();
						conn.setConnectTimeout(10000);
						conn.setReadTimeout(20000);
						conn.setRequestMethod("GET");
						if (conn.getResponseCode() != 200) {
							throw new Exception("HTTP " + conn.getResponseCode());
						}
					}

					BufferedReader reader = new BufferedReader(new InputStreamReader(conn.getInputStream()));
					StringBuilder sb = new StringBuilder();
					String line;
					while ((line = reader.readLine()) != null) {
						sb.append(line);
					}
					reader.close();
					JSONObject json = new JSONObject(sb.toString());
					JSONArray files = json.optJSONArray("files");
					if (files == null || working_directory == null) {
						throw new Exception("Manifiesto de actualización inválido.");
					}

					final List<JSONObject> filesToDownload = new ArrayList<>();
					for (int i = 0; i < files.length(); i++) {
						JSONObject fileObj = files.getJSONObject(i);
						String relPath = fileObj.getString("path");
						if (relPath.endsWith(".apk") || relPath.endsWith(".exe") || relPath.endsWith(".zip") || relPath.contains("AniDimension-Android")) {
							continue;
						}
						String remoteMd5 = fileObj.getString("md5");
						File localFile = new File(working_directory, relPath);
						boolean needsDownload = !localFile.exists();
						if (!needsDownload) {
							String localMd5 = calculateMD5(localFile);
							if (!remoteMd5.equalsIgnoreCase(localMd5)) {
								needsDownload = true;
							}
						}
						if (needsDownload) {
							filesToDownload.add(fileObj);
						}
					}

					if (!filesToDownload.isEmpty()) {
						final int total = filesToDownload.size();
						final String finalApiUrl = apiUrl;
						runOnUiThread(new Runnable() {
							@Override
							public void run() {
								if (progressBar != null) {
									progressBar.setIndeterminate(false);
									progressBar.setMax(total);
									progressBar.setProgress(0);
								}
								if (statusText != null) {
									statusText.setText("Descargando contenido del juego (0/" + total + ")...\nPor favor espera.");
								}
							}
						});

						final java.util.concurrent.atomic.AtomicInteger done = new java.util.concurrent.atomic.AtomicInteger(0);
						final java.util.concurrent.atomic.AtomicInteger failed = new java.util.concurrent.atomic.AtomicInteger(0);
						java.util.concurrent.ExecutorService pool = java.util.concurrent.Executors.newFixedThreadPool(6);

						for (final JSONObject fileObj : filesToDownload) {
							pool.submit(new Runnable() {
								@Override
								public void run() {
									try {
										String relPath = fileObj.getString("path");
										String fileUrl = fileObj.getString("url");
										String fullUrl = (fileUrl.startsWith("http://") || fileUrl.startsWith("https://"))
											? fileUrl : (finalApiUrl + fileUrl);
										File localFile = new File(working_directory, relPath);
										boolean ok = false;
										for (int attempt = 1; attempt <= 3 && !ok; attempt++) {
											if (downloadFileStrict(fullUrl, localFile)) {
												ok = true;
											} else {
												try { Thread.sleep(350L * attempt); } catch (InterruptedException ignored) {}
											}
										}
										if (!ok) {
											failed.incrementAndGet();
											return;
										}
										final int cur = done.incrementAndGet();
										final int pct = (total > 0) ? (int) ((cur * 100L) / total) : 0;
										runOnUiThread(new Runnable() {
											@Override
											public void run() {
												if (statusText != null) {
													statusText.setText("Descargando contenido del juego (" + cur + "/" + total + ")\nProgreso: " + pct + "%");
												}
												if (progressBar != null) {
													progressBar.setProgress(cur);
												}
											}
										});
									} catch (Exception ex) {
										failed.incrementAndGet();
									}
								}
							});
						}
						pool.shutdown();
						pool.awaitTermination(30, java.util.concurrent.TimeUnit.MINUTES);

						if (failed.get() > 0) {
							errorMessage = "No se pudieron descargar " + failed.get() + " archivo(s) del juego. Debes completar el 100% para ingresar.";
						} else {
							runOnUiThread(new Runnable() {
								@Override
								public void run() {
									if (statusText != null) {
										statusText.setText("¡Juego actualizado al 100%! Iniciando Ani Dimension...");
									}
								}
							});
						}
					} else {
						runOnUiThread(new Runnable() {
							@Override
							public void run() {
								if (statusText != null) {
									statusText.setText("Juego actualizado. Iniciando Ani Dimension...");
								}
							}
						});
					}
				} catch (Exception e) {
					Log.e("AniDimensionUpdate", "Update error: " + e.getMessage());
					errorMessage = "Se requiere conexión a internet para descargar el contenido del juego.\n(" + e.getMessage() + ")";
				}

				if (errorMessage != null) {
					final String finalErr = errorMessage;
					runOnUiThread(new Runnable() {
						@Override
						public void run() {
							if (statusText != null) statusText.setText("Actualización incompleta.");
							new AlertDialog.Builder(MainActivity.this)
								.setTitle("Actualización Requerida")
								.setMessage(finalErr)
								.setCancelable(false)
								.setPositiveButton("Reintentar", (d, w) -> checkRemoteUpdates(progressBar, statusText, onComplete))
								.setNegativeButton("Salir", (d, w) -> finishAffinity())
								.show();
						}
					});
					return;
				}
				runOnUiThread(onComplete);
			}
		}).start();
	}

	private static boolean downloadFileStrict(String fileUrl, File destFile) {
		try {
			File parent = destFile.getParentFile();
			if (parent != null && !parent.exists()) parent.mkdirs();
			URL url = new URL(fileUrl);
			HttpURLConnection conn = (HttpURLConnection) url.openConnection();
			conn.setConnectTimeout(10000);
			conn.setReadTimeout(20000);
			conn.setRequestMethod("GET");
			if (conn.getResponseCode() != 200) return false;
			File tmp = new File(destFile.getAbsolutePath() + ".tmp");
			java.io.InputStream is = conn.getInputStream();
			java.io.FileOutputStream fos = new java.io.FileOutputStream(tmp);
			byte[] buf = new byte[16384];
			int n;
			while ((n = is.read(buf)) != -1) fos.write(buf, 0, n);
			fos.flush();
			fos.close();
			is.close();
			if (destFile.exists()) destFile.delete();
			return tmp.renameTo(destFile);
		} catch (Exception e) {
			Log.e("AniDimensionUpdate", "Failed " + fileUrl + ": " + e.getMessage());
			return false;
		}
	}

	private static String calculateMD5(File file) {
		try {
			MessageDigest md = MessageDigest.getInstance("MD5");
			FileInputStream fis = new FileInputStream(file);
			byte[] buffer = new byte[8192];
			int read;
			while ((read = fis.read(buffer)) > 0) {
				md.update(buffer, 0, read);
			}
			fis.close();
			byte[] digest = md.digest();
			StringBuilder sb = new StringBuilder();
			for (byte b : digest) {
				sb.append(String.format("%02x", b));
			}
			return sb.toString();
		} catch (Exception e) {
			return "";
		}
	}

	private static void downloadFile(String fileUrl, File destFile) {
		try {
			File parent = destFile.getParentFile();
			if (parent != null && !parent.exists()) {
				parent.mkdirs();
			}
			URL url = new URL(fileUrl);
			HttpURLConnection conn = (HttpURLConnection) url.openConnection();
			conn.setConnectTimeout(4000);
			conn.setReadTimeout(10000);
			if (conn.getResponseCode() == 200) {
				InputStream in = conn.getInputStream();
				File tempFile = new File(destFile.getAbsolutePath() + ".tmp");
				FileOutputStream out = new FileOutputStream(tempFile);
				byte[] buffer = new byte[8192];
				int read;
				while ((read = in.read(buffer)) > 0) {
					out.write(buffer, 0, read);
				}
				out.flush();
				out.close();
				in.close();
				if (destFile.exists()) {
					destFile.delete();
				}
				tempFile.renameTo(destFile);
				Log.i("AniDimensionUpdate", "Downloaded updated file on Android: " + destFile.getName());
			}
		} catch (Exception e) {
			Log.e("AniDimensionUpdate", "Failed to download " + fileUrl + ": " + e.getMessage());
		}
	}

	private void launchGame() {
		Log.i("AniDimension", "launchGame called -> enforcing mandatory checkRemoteUpdates first.");
		runOnUiThread(() -> {
			android.widget.LinearLayout root = new android.widget.LinearLayout(MainActivity.this);
			root.setOrientation(android.widget.LinearLayout.VERTICAL);
			root.setGravity(android.view.Gravity.CENTER);
			root.setBackgroundColor(android.graphics.Color.parseColor("#0A1020"));
			try {
				int bgId = getResources().getIdentifier("bg_update", "drawable", getPackageName());
				if (bgId != 0) root.setBackgroundResource(bgId);
			} catch (Exception ignored) {}
			int pad = (int) (32 * getResources().getDisplayMetrics().density);
			root.setPadding(pad, pad, pad, pad);

			android.widget.LinearLayout card = new android.widget.LinearLayout(MainActivity.this);
			card.setOrientation(android.widget.LinearLayout.VERTICAL);
			card.setGravity(android.view.Gravity.CENTER);
			card.setBackgroundColor(android.graphics.Color.parseColor("#CC0A1020"));
			int cpad = (int) (24 * getResources().getDisplayMetrics().density);
			card.setPadding(cpad, cpad, cpad, cpad);

			TextView title = new TextView(MainActivity.this);
			title.setText("ANI DIMENSION");
			title.setTextSize(22f);
			title.setTypeface(null, android.graphics.Typeface.BOLD);
			title.setTextColor(android.graphics.Color.parseColor("#38BDF8"));
			title.setGravity(android.view.Gravity.CENTER);
			card.addView(title);

			TextView statusText = new TextView(MainActivity.this);
			statusText.setText("Verificando contenido del juego...");
			statusText.setTextSize(15f);
			statusText.setTextColor(android.graphics.Color.WHITE);
			statusText.setGravity(android.view.Gravity.CENTER);
			statusText.setPadding(0, cpad / 2, 0, cpad / 2);
			card.addView(statusText);

			ProgressBar progressBar = new ProgressBar(MainActivity.this, null, android.R.attr.progressBarStyleHorizontal);
			progressBar.setIndeterminate(true);
			android.widget.LinearLayout.LayoutParams pbLp = new android.widget.LinearLayout.LayoutParams(
				android.widget.LinearLayout.LayoutParams.MATCH_PARENT,
				android.widget.LinearLayout.LayoutParams.WRAP_CONTENT
			);
			progressBar.setLayoutParams(pbLp);
			card.addView(progressBar);

			root.addView(card, new android.widget.LinearLayout.LayoutParams(
				android.widget.LinearLayout.LayoutParams.MATCH_PARENT,
				android.widget.LinearLayout.LayoutParams.WRAP_CONTENT
			));
			setContentView(root);

			checkRemoteUpdates(progressBar, statusText, () -> launchNativeGameInternal());
		});
	}

	private void launchNativeGameInternal() {
		Log.i("AniDimension", "launchNativeGameInternal called. Working dir: " + working_directory + ", Data dir: " + data_directory);
		// CRITICAL: NEVER set use_windbot = true on Android.
		// Loading Mono (libmonosgen-2.0.so / libWindbot) causes an immediate native SIGSEGV crash on Android 14 after "Juego al dia".
		boolean use_windbot = false;

		ArrayList<String> argsList = new ArrayList<>();
		if (changelog) {
			argsList.add("-l");
		}
		if (data_directory != null && !data_directory.isEmpty()) {
			argsList.add("-U");
			argsList.add(data_directory);
		}
		argsList.add("-C");
		argsList.add(working_directory + "/");

		String[] strArr = argsList.toArray(new String[0]);
		Log.i("AniDimension", "Starting EpNativeActivity with arguments: " + Arrays.toString(strArr));

		try {
			var intent = new Intent(this, EpNativeActivity.class);
			intent.putExtra("ARGUMENTS", strArr);
			intent.putExtra("USE_WINDBOT", use_windbot);
			intent.putExtra("WORKING_DIR", working_directory);
			intent.putExtra("SCOPED_STORAGE_DIR", data_directory);
			intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP);
			startActivity(intent);
			finish();
		} catch (Throwable t) {
			Log.e("EDOPro", "startActivity(EpNativeActivity) failed: " + t.getMessage(), t);
			CrashReporter.report(t, "startActivity(EpNativeActivity) failed");
		}
	}

	public void getWorkingDirectory() {
		var file = new File(getFilesDir(), "working_dir");
		if (file.exists()) {
			try {
				BufferedReader br = new BufferedReader(new FileReader(file));
				working_directory = br.readLine();
				br.close();
			} catch (IOException e) {
				Log.e("EDOPro", "working directory file found but not read: " + e.getMessage());
			}
		}
		file = new File(getFilesDir(), "data_dir");
		if (file.exists()) {
			try {
				BufferedReader br = new BufferedReader(new FileReader(file));
				data_directory = br.readLine();
				br.close();
			} catch (IOException e) {
				Log.e("EDOPro", "working directory file found but not read: " + e.getMessage());
			}
		}

		if (wantsScopedStorage && data_directory != null) {
			var storage = new StorageOperations(this, data_directory);
			if (!storage.hasAccess()) {
				reauthorizeDataDir();
				return;
			}
		}

		if (working_directory != null) {
			copyAssetsPrompt(working_directory);
			return;
		}
		getDefaultPath();
	}

	public void getDefaultPath() {
		final File path;
		if (wantsScopedStorage) {
			File ext = getExternalFilesDir("EDOPro");
			if (ext == null) {
				ext = new File(getFilesDir(), "EDOPro");
			}
			path = ext;
		} else {
			File ext = Environment.getExternalStorageDirectory();
			if (ext == null) {
				ext = getFilesDir();
			}
			path = new File(ext, "EDOPro");
		}
		final String dest_dir = path.getAbsolutePath();
		if (!dest_dir.isEmpty()) {
			if (!path.exists()) {
				path.mkdirs();
			}
			setWorkingDir(dest_dir);
		}
	}

	@RequiresApi(Build.VERSION_CODES.LOLLIPOP)
	public void chooseWorkingDir() {
		var i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
		if (android.os.Build.VERSION.SDK_INT >= 26) {
			var suggestedPath = Environment.getExternalStorageDirectory().getPath() + "/EDOPro";
			Log.d("EDOPro", suggestedPath);
			i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, Uri.parse(suggestedPath));
		}
		i.addCategory(Intent.CATEGORY_DEFAULT);
		i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
		i.addFlags(Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
		i.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);  // not yet used properly
		i.putExtra(Intent.EXTRA_LOCAL_ONLY, true);  // Only allow local folders.
		startActivityForResult(Intent.createChooser(i, "Choose directory"), CHOOSE_WORKING_DIR);
	}

	@RequiresApi(Build.VERSION_CODES.R)
	public void chooseDataDir(String base_dir) {
		var i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
		var suggestedPath = Environment.getExternalStorageDirectory().getPath() + "/EDOPro";
		Log.d("EDOPro", suggestedPath);
		i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, Uri.parse(suggestedPath));
		i.addCategory(Intent.CATEGORY_DEFAULT);
		i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
		i.addFlags(Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
		i.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);  // not yet used properly
		i.putExtra(Intent.EXTRA_LOCAL_ONLY, true);  // Only allow local folders.
		working_directory = base_dir;
		startActivityForResult(Intent.createChooser(i, "Choose directory"), CHOOSE_DATA_DIR);
	}

	@RequiresApi(Build.VERSION_CODES.R)
	public void reauthorizeDataDir() {
		AlertDialog.Builder builder = new AlertDialog.Builder(this);
		builder.setMessage(getResources().getString(R.string.reconfirm_data_dir))
				.setCancelable(false)
				.setPositiveButton("OK", (dialog, id) -> {
					var i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
					var suggestedPath = Environment.getExternalStorageDirectory().getPath() + "/EDOPro";
					Log.d("EDOPro", suggestedPath);
					i.putExtra(DocumentsContract.EXTRA_INITIAL_URI, Uri.parse(data_directory));
					i.addCategory(Intent.CATEGORY_DEFAULT);
					i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
					i.addFlags(Intent.FLAG_GRANT_PREFIX_URI_PERMISSION);
					i.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);  // not yet used properly
					i.putExtra(Intent.EXTRA_LOCAL_ONLY, true);  // Only allow local folders.
					startActivityForResult(Intent.createChooser(i, "Choose directory"), REAUTHORIZE_DATA_DIR);
				});

		AlertDialog alert = builder.create();
		alert.show();
	}

	public void setWorkingDir(String dest_dir, String data_dir) {
		{
			working_directory = dest_dir;
			var file = new File(getFilesDir(), "working_dir");
			try {
				var fOut = new FileOutputStream(file);
				new OutputStreamWriter(fOut).append(dest_dir).close();
				fOut.close();
			} catch (Exception e) {
				Log.e("EDOPro", "cannot write to working directory file: " + e.getMessage());
				finish();
				return;
			}
		}
		if (data_dir != null && !data_dir.equals(data_directory)) {
			data_directory = data_dir;
			var file = new File(getFilesDir(), "data_dir");
			try {
				var fOut = new FileOutputStream(file);
				new OutputStreamWriter(fOut).append(data_dir).close();
				fOut.close();
			} catch (Exception e) {
				Log.e("EDOPro", "cannot write to working directory file: " + e.getMessage());
				finish();
				return;
			}
		}
		copyAssetsPrompt(dest_dir);
	}

	public void setWorkingDir(String dest_dir) {
		setWorkingDir(dest_dir, null);
	}

	public void copyAssetsPrompt(final String working_dir) {
		changelog = false;
		var file = new File(getFilesDir(), "assets_copied");
		boolean hasCoreFiles = new File(working_dir, "config/strings.conf").exists()
				&& (new File(working_dir, "cards.cdb").exists() || new File(working_dir, "expansions/cards.cdb").exists());
		if (file.exists() && hasCoreFiles) {
			try {
				var fileReader = new BufferedReader(new FileReader(file));
				var line = fileReader.readLine();
				int prevversion = Integer.parseInt(line);
				if (prevversion < BuildConfig.VERSION_CODE) {
					try {
						copyCertificate();
						//creates the empty assets_copied file
						new PrintWriter(file).close();
						Toast.makeText(this, getResources().getString(R.string.copying_update), Toast.LENGTH_LONG).show();
						copyAssets(working_dir, true);
					} catch (Exception ignored) {
					}
				} else {
					next();
				}
				return;
			} catch (Exception ignored) {
			}
		}
		copyCertificate();
		// Automatically extract/update full game assets if missing core database or on fresh install
		copyAssets(working_dir, false);
	}

	public void copyCertificate() {
		try {
			var certout = new File(getFilesDir(), "cacert.pem");
			if (certout.exists()) {
				Log.i("EDOPro", "Certificate file already copied");
			} else {
				var certin = getAssets().open("cacert.pem");
				try {
					var fOut = new FileOutputStream(certout);
					var buffer = new byte[1024];
					int length;
					while ((length = certin.read(buffer)) > 0) {
						fOut.write(buffer, 0, length);
					}
					fOut.close();
				} catch (Exception e) {
					Log.e("EDOPro", "cannot copy certificate file: " + e.getMessage());
				}
			}
		} catch (IOException e) {
			e.printStackTrace();
		}
	}

	public void copyAssets(String working_dir, boolean isUpdate) {
		changelog = true;
		Intent intent = new Intent(this, AssetCopy.class);
		var params = new Bundle();
		params.putString("workingDir", working_dir);
		params.putBoolean("isUpdate", isUpdate);
		intent.putExtras(params);
		startActivityForResult(intent, COPY_ASSETS);
	}
}
