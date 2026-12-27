package com.esp32.textreader;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.os.Handler;
import android.os.Looper;
import com.getcapacitor.JSObject;
import com.getcapacitor.Plugin;
import com.getcapacitor.PluginCall;
import com.getcapacitor.PluginMethod;
import com.getcapacitor.annotation.CapacitorPlugin;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.concurrent.atomic.AtomicBoolean;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Sends a photo to Gemini. The app is bound to the camera's Wi-Fi (no internet),
 * so this request is sent over mobile data when it is available.
 */
@CapacitorPlugin(name = "GeminiOcr")
public class GeminiOcrPlugin extends Plugin {

    private static final String MODEL = "gemini-3.8-flash";
    private static final String PROMPT =
        "Read all the handwritten and printed text in this image exactly as written. "
        + "Do not correct spelling or add anything. Write [unclear] for a word you cannot read. "
        + "Reply with the text only.";

    @PluginMethod
    public void recognizeText(final PluginCall call) {
        final String base64 = call.getString("base64");
        final String apiKey = call.getString("apiKey");
        if (base64 == null || apiKey == null || apiKey.isEmpty()) {
            call.reject("Image and API key are required");
            return;
        }

        final ConnectivityManager cm =
            (ConnectivityManager) getContext().getSystemService(Context.CONNECTIVITY_SERVICE);
        final AtomicBoolean started = new AtomicBoolean(false);

        // Router Wi-Fi with internet: use it directly.
        Network current = cm.getBoundNetworkForProcess();
        if (current == null) current = cm.getActiveNetwork();
        NetworkCapabilities caps = current == null ? null : cm.getNetworkCapabilities(current);
        if (caps != null && caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED)) {
            send(call, base64, apiKey, current, cm, null);
            return;
        }

        final ConnectivityManager.NetworkCallback callback = new ConnectivityManager.NetworkCallback() {
            @Override
            public void onAvailable(Network network) {
                if (started.compareAndSet(false, true)) {
                    send(call, base64, apiKey, network, cm, this);
                }
            }
        };

        try {
            NetworkRequest request = new NetworkRequest.Builder()
                .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .addTransportType(NetworkCapabilities.TRANSPORT_CELLULAR)
                .build();
            cm.requestNetwork(request, callback);
        } catch (Exception e) {
            started.set(true);
            send(call, base64, apiKey, null, cm, null);
            return;
        }

        // No mobile data after 8 seconds: use the current network (works on normal Wi-Fi).
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            if (started.compareAndSet(false, true)) {
                send(call, base64, apiKey, null, cm, callback);
            }
        }, 8000);
    }

    private void send(final PluginCall call, final String base64, final String apiKey,
                      final Network network, final ConnectivityManager cm,
                      final ConnectivityManager.NetworkCallback callback) {
        new Thread(() -> {
            HttpURLConnection conn = null;
            try {
                JSONObject imagePart = new JSONObject().put("inline_data", new JSONObject()
                    .put("mime_type", "image/jpeg")
                    .put("data", base64.substring(base64.indexOf(',') + 1)));
                JSONArray parts = new JSONArray()
                    .put(new JSONObject().put("text", PROMPT))
                    .put(imagePart);
                JSONObject body = new JSONObject()
                    .put("contents", new JSONArray().put(new JSONObject().put("parts", parts)));

                URL url = new URL("https://generativelanguage.googleapis.com/v1beta/models/"
                    + MODEL + ":generateContent");
                conn = (HttpURLConnection) (network != null
                    ? network.openConnection(url) : url.openConnection());
                conn.setRequestMethod("POST");
                conn.setConnectTimeout(15000);
                conn.setReadTimeout(60000);
                conn.setDoOutput(true);
                conn.setRequestProperty("Content-Type", "application/json");
                conn.setRequestProperty("x-goog-api-key", apiKey);
                try (OutputStream out = conn.getOutputStream()) {
                    out.write(body.toString().getBytes("UTF-8"));
                }

                int status = conn.getResponseCode();
                String reply = readAll(status < 400 ? conn.getInputStream() : conn.getErrorStream());
                if (status >= 400) {
                    call.reject("Gemini error " + status + ": " + errorMessage(reply));
                    return;
                }

                JSONArray replyParts = new JSONObject(reply)
                    .getJSONArray("candidates").getJSONObject(0)
                    .getJSONObject("content").getJSONArray("parts");
                StringBuilder text = new StringBuilder();
                for (int i = 0; i < replyParts.length(); i++) {
                    JSONObject part = replyParts.getJSONObject(i);
                    if (!part.optBoolean("thought", false)) {
                        text.append(part.optString("text", ""));
                    }
                }
                JSObject result = new JSObject();
                result.put("text", text.toString().trim());
                call.resolve(result);
            } catch (Exception e) {
                call.reject("Could not reach Gemini: " + e.getMessage());
            } finally {
                if (conn != null) conn.disconnect();
                if (callback != null) {
                    try {
                        cm.unregisterNetworkCallback(callback);
                    } catch (IllegalArgumentException ignored) {
                        // already released
                    }
                }
            }
        }).start();
    }

    private static String readAll(InputStream in) throws IOException {
        if (in == null) return "";
        try (InputStream stream = in) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buffer = new byte[8192];
            int n;
            while ((n = stream.read(buffer)) != -1) out.write(buffer, 0, n);
            return out.toString("UTF-8");
        }
    }

    private static String errorMessage(String reply) {
        try {
            return new JSONObject(reply).getJSONObject("error").getString("message");
        } catch (Exception e) {
            return "request failed";
        }
    }
}
