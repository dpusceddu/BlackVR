package org.blackvr.game;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.CountDownLatch;

// 2D panel activity running in :setup (outside Horizon OS's 3-core /immersive cpuset so all 6 CPU cores are used
// for first-launch recompilation and Android's document picker opens smoothly without VR mode transitions).
public class SetupActivity extends Activity {
    private static final int REQ_PICK_ISO = 4202;

    private native boolean nativeRunSetup();

    private BlackSetupView setupView;
    private volatile boolean cancelled = false;
    private volatile boolean launchedVr = false;
    private volatile CountDownLatch pickLatch;
    private volatile int pickedFd = -1;
    private volatile CountDownLatch promptLatch;
    private volatile boolean promptResult = false;
    private volatile boolean promptCheckboxValue = false;
    private Bundle launchExtras;

    private void launchVrAndFinish() {
        launchedVr = true;
        Intent vr = new Intent(SetupActivity.this, BlackActivity.class);
        vr.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK);
        if (launchExtras != null) vr.putExtras(launchExtras);
        vr.putExtra("skip_setup", true);
        startActivity(vr);
        finish();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        launchExtras = getIntent().getExtras();

        // Fast path: game ISO and current libblack_code.so are already ready -> jump straight into immersive VR.
        if (!QuestStorage.needsSetup(this)) {
            launchVrAndFinish();
            return;
        }

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        QuestStorage.exportCommonEnv(this);

        setupView = new BlackSetupView(this);
        setContentView(setupView);

        Thread worker = new Thread(new Runnable() {
            @Override
            public void run() {
                boolean ok = false;
                try {
                    QuestStorage.extractCompilerAssets(SetupActivity.this);
                    System.loadLibrary("main");
                    ok = nativeRunSetup();
                } catch (Throwable t) {
                    android.util.Log.e("Black", "nativeRunSetup failed", t);
                }
                boolean playNow = false;
                if (ok && !cancelled) {
                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                        }
                    });
                    playNow = showPrompt("Black VR", "RECOMPILATION COMPLETE",
                            "Black VR is ready to play.", "PLAY", "EXIT");
                }
                final boolean launchVr = playNow;
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        if (launchVr && !cancelled) {
                            launchVrAndFinish();
                        } else {
                            finish();
                        }
                    }
                });
            }
        }, "BlackSetup");
        worker.start();
    }

    @Override
    protected void onDestroy() {
        cancelled = true;
        CountDownLatch pl = pickLatch;
        pickLatch = null;
        if (pl != null) pl.countDown();
        CountDownLatch pr = promptLatch;
        promptLatch = null;
        if (pr != null) pr.countDown();
        super.onDestroy();
        if (isFinishing() && setupView != null) {
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    // --- JNI callbacks invoked from native setup thread ---

    public int isSetupCancelled() {
        return cancelled ? 1 : 0;
    }

    public int openSavedIsoFd() {
        return QuestStorage.openSavedIsoFd(this);
    }

    public String getSavedIsoName() {
        return QuestStorage.getSavedIsoName(this);
    }

    public void clearSavedIso() {
        QuestStorage.clearSavedIso(this);
    }

    public int pickIsoFd() {
        final CountDownLatch latch = new CountDownLatch(1);
        pickedFd = -1;
        pickLatch = latch;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                try {
                    Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                    intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
                    startActivityForResult(intent, REQ_PICK_ISO);
                } catch (Exception e) {
                    android.util.Log.e("Black", "pickIsoFd could not start picker: " + e);
                    pickedFd = -1;
                    latch.countDown();
                }
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return -1;
        }
        return pickedFd;
    }

    public void updateProgress(final String title, final String stage, final String detail,
                               final float fraction, final String footer) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                setupView.setState(title, stage, detail, fraction, footer, null, null, false, false);
            }
        });
    }

    public boolean showPrompt(final String title, final String stage, final String body,
                              final String confirmLabel, final String cancelLabel) {
        return showPromptWithCheckbox(title, stage, body, confirmLabel, cancelLabel, null, false);
    }

    public boolean showPromptWithCheckbox(final String title, final String stage, final String body,
                                          final String confirmLabel, final String cancelLabel,
                                          final String checkboxLabel, final boolean initialChecked) {
        final CountDownLatch latch = new CountDownLatch(1);
        promptResult = false;
        promptCheckboxValue = initialChecked;
        promptLatch = latch;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                setupView.setState(title, stage, body, -1.0f, confirmLabel, cancelLabel,
                        checkboxLabel, initialChecked, true);
            }
        });
        try {
            latch.await();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return false;
        }
        return promptResult && !cancelled;
    }

    public boolean getPromptCheckboxValue() {
        return promptCheckboxValue;
    }

    public void showMessage(final String title, final String body) {
        showPrompt(title, "NOTICE", body, "CLOSE", null);
    }

    private void resolvePrompt(boolean confirmed) {
        CountDownLatch latch = promptLatch;
        if (latch == null) return;
        promptResult = confirmed;
        promptLatch = null;
        latch.countDown();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQ_PICK_ISO) {
            int fd = -1;
            if (resultCode == RESULT_OK && data != null && data.getData() != null) {
                Uri uri = data.getData();
                try {
                    getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
                } catch (Exception e) {
                    android.util.Log.w("Black", "takePersistableUriPermission failed: " + e);
                }
                try {
                    ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
                    if (pfd != null) {
                        fd = pfd.detachFd();
                        QuestStorage.saveIso(this, uri, QuestStorage.queryDisplayName(this, uri));
                    }
                } catch (Exception e) {
                    android.util.Log.e("Black", "openFileDescriptor failed: " + e);
                }
            }
            pickedFd = fd;
            CountDownLatch latch = pickLatch;
            pickLatch = null;
            if (latch != null) latch.countDown();
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (promptLatch != null) {
            if (keyCode == KeyEvent.KEYCODE_BUTTON_A || keyCode == KeyEvent.KEYCODE_DPAD_CENTER ||
                keyCode == KeyEvent.KEYCODE_ENTER) {
                resolvePrompt(true);
                return true;
            }
            if (keyCode == KeyEvent.KEYCODE_BUTTON_B || keyCode == KeyEvent.KEYCODE_BACK) {
                resolvePrompt(false);
                return true;
            }
            if ((keyCode == KeyEvent.KEYCODE_BUTTON_X || keyCode == KeyEvent.KEYCODE_SPACE) &&
                setupView != null && setupView.hasCheckbox()) {
                setupView.toggleCheckbox();
                return true;
            }
        }
        return super.onKeyDown(keyCode, event);
    }

    // Custom Canvas view matching Black's menu aesthetic (1280x720 logical layout scaled cleanly to the 2D panel).
    private final class BlackSetupView extends View {
        private static final float LOGICAL_W = 1280f;
        private static final float LOGICAL_H = 720f;

        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Typeface boldFace;
        private final Typeface regularFace;

        private String title = "BLACK VR";
        private String stage = "INITIALIZING";
        private String detail = "";
        private float fraction = -1.0f;
        private String primaryLabel = null;
        private String secondaryLabel = null;
        private String checkboxLabel = null;
        private boolean checkboxChecked = false;
        private boolean interactive = false;

        private final RectF primaryRect = new RectF();
        private final RectF secondaryRect = new RectF();
        private final RectF checkboxRect = new RectF();
        private int pressedButton = 0;  // 0 none, 1 primary, 2 secondary, 3 checkbox
        private float scale = 1f;
        private float offsetX = 0f;
        private float offsetY = 0f;
        private Bitmap backdropBitmap = null;
        private LinearGradient titleShader = null;
        private LinearGradient meterShader = null;

        BlackSetupView(Context context) {
            super(context);
            boldFace = loadFace(new String[] {"/system/fonts/SourceSansPro-Bold.ttf",
                                              "/system/fonts/DroidSans-Bold.ttf"}, Typeface.DEFAULT_BOLD);
            regularFace = loadFace(new String[] {"/system/fonts/SourceSansPro-SemiBold.ttf",
                                                 "/system/fonts/SourceSansPro-Regular.ttf"}, Typeface.SANS_SERIF);
        }

        private Typeface loadFace(String[] paths, Typeface fallback) {
            for (String p : paths) {
                File f = new File(p);
                if (f.isFile()) {
                    try {
                        return Typeface.createFromFile(f);
                    } catch (Exception ignored) {
                    }
                }
            }
            return fallback;
        }

        private boolean same(String a, String b) {
            return a == null ? b == null : a.equals(b);
        }

        void setState(String title, String stage, String detail, float fraction,
                      String primaryLabel, String secondaryLabel, String checkboxLabel,
                      boolean checkboxChecked, boolean interactive) {
            String nextTitle = title != null ? title : "BLACK VR";
            String nextStage = stage != null ? stage : "";
            String nextDetail = detail != null ? detail : "";
            if (same(this.title, nextTitle) && same(this.stage, nextStage) && same(this.detail, nextDetail) &&
                this.fraction == fraction && same(this.primaryLabel, primaryLabel) &&
                same(this.secondaryLabel, secondaryLabel) && same(this.checkboxLabel, checkboxLabel) &&
                this.checkboxChecked == checkboxChecked && this.interactive == interactive) {
                return;
            }
            this.title = nextTitle;
            this.stage = nextStage;
            this.detail = nextDetail;
            this.fraction = fraction;
            this.primaryLabel = primaryLabel;
            this.secondaryLabel = secondaryLabel;
            this.checkboxLabel = checkboxLabel;
            this.checkboxChecked = checkboxChecked;
            this.interactive = interactive;
            this.pressedButton = 0;
            invalidate();
        }

        boolean hasCheckbox() {
            return interactive && checkboxLabel != null && !checkboxLabel.isEmpty();
        }

        void toggleCheckbox() {
            if (!hasCheckbox()) return;
            checkboxChecked = !checkboxChecked;
            promptCheckboxValue = checkboxChecked;
            invalidate();
        }

        private String upper(String s) {
            return s == null ? "" : s.toUpperCase(Locale.US);
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            int vw = getWidth();
            int vh = getHeight();
            if (vw <= 0 || vh <= 0) return;

            canvas.drawColor(Color.rgb(4, 7, 6));
            scale = Math.min(vw / LOGICAL_W, vh / LOGICAL_H);
            offsetX = (vw - LOGICAL_W * scale) * 0.5f;
            offsetY = (vh - LOGICAL_H * scale) * 0.5f;

            canvas.save();
            canvas.translate(offsetX, offsetY);
            canvas.scale(scale, scale);

            final float stripL = 248f;
            final float stripR = 472f;
            if (backdropBitmap == null) {
                backdropBitmap = Bitmap.createBitmap((int) LOGICAL_W, (int) LOGICAL_H, Bitmap.Config.ARGB_8888);
                Canvas bg = new Canvas(backdropBitmap);
                Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
                p.setShader(new LinearGradient(0f, 0f, LOGICAL_W, LOGICAL_H,
                        new int[] {Color.rgb(5, 8, 7), Color.rgb(16, 25, 20), Color.rgb(7, 11, 9)},
                        new float[] {0f, 0.55f, 1f}, Shader.TileMode.CLAMP));
                p.setStyle(Paint.Style.FILL);
                bg.drawRect(0f, 0f, LOGICAL_W, LOGICAL_H, p);
                p.setShader(null);

                p.setColor(Color.rgb(1, 2, 2));
                bg.drawRect(stripL, 0f, stripR, LOGICAL_H, p);
                p.setColor(Color.rgb(16, 20, 18));
                bg.drawRect(stripL + 8f, 0f, stripL + 10f, LOGICAL_H, p);
                bg.drawRect(stripR - 10f, 0f, stripR - 8f, LOGICAL_H, p);

                p.setColor(Color.rgb(204, 212, 202));
                bg.drawRect(stripL - 2f, 0f, stripL + 1f, LOGICAL_H, p);
                bg.drawRect(stripR - 1f, 0f, stripR + 2f, LOGICAL_H, p);
                p.setColor(Color.rgb(128, 138, 130));
                bg.drawRect(stripL + 4f, 0f, stripL + 5f, LOGICAL_H, p);
                bg.drawRect(stripR - 5f, 0f, stripR - 4f, LOGICAL_H, p);

                for (int y = 4; y < (int) LOGICAL_H; y += 8) {
                    boolean major = (y % 40) == 4;
                    float len = major ? 12f : 6f;
                    p.setColor(major ? Color.rgb(170, 180, 170) : Color.rgb(96, 108, 100));
                    bg.drawRect(stripL - 2f - len, y, stripL - 2f, y + 1f, p);
                    bg.drawRect(stripR + 2f, y, stripR + 2f + len, y + 1f, p);
                }
            }
            canvas.drawBitmap(backdropBitmap, 0f, 0f, null);

            final float colX = 532f;
            final float boxL = 516f;
            final float boxR = 1132f;
            final float maxW = boxR - colX;

            // Brushed metallic-brass title header.
            String header = upper(title.isEmpty() ? "BLACK VR" : title);
            paint.setTypeface(boldFace);
            paint.setTextSize(54f);
            paint.setLetterSpacing(0.12f);
            paint.setColor(Color.argb(170, 0, 0, 0));
            canvas.drawText(header, colX + 2f, 132f, paint);
            if (titleShader == null) {
                titleShader = new LinearGradient(0f, 82f, 0f, 136f,
                        Color.rgb(234, 211, 162), Color.rgb(122, 99, 58), Shader.TileMode.CLAMP);
            }
            paint.setShader(titleShader);
            canvas.drawText(header, colX, 130f, paint);
            paint.setShader(null);

            paint.setTypeface(regularFace);
            paint.setTextSize(19f);
            paint.setLetterSpacing(0.14f);
            paint.setColor(Color.rgb(88, 100, 92));
            canvas.drawText("FIRST-TIME SETUP", colX + 2f, 166f, paint);

            // Signature white horizontal crosshair focus bar across the active status line.
            final float barY = 236f;
            final float barH = 48f;
            final float lineY = barY + barH * 0.5f;
            paint.setColor(Color.rgb(232, 238, 230));
            canvas.drawRect(stripR + 2f, lineY, boxL, lineY + 2f, paint);
            canvas.drawRect(boxR, lineY, LOGICAL_W, lineY + 2f, paint);
            paint.setColor(Color.argb(215, 2, 4, 3));
            canvas.drawRect(boxL, barY, boxR, barY + barH, paint);
            paint.setColor(Color.rgb(232, 238, 230));
            canvas.drawRect(boxL, barY, boxL + 2f, barY + barH, paint);
            canvas.drawRect(boxR - 2f, barY, boxR, barY + barH, paint);

            String active = upper(stage.isEmpty() ? "STATUS" : stage);
            paint.setTypeface(boldFace);
            float activeSize = 27f;
            paint.setLetterSpacing(0.08f);
            paint.setTextSize(activeSize);
            while (activeSize > 17f && paint.measureText(active) > maxW - 18f) {
                activeSize -= 2f;
                paint.setTextSize(activeSize);
                if (activeSize <= 21f) paint.setLetterSpacing(0.03f);
            }
            Paint.FontMetrics fm = paint.getFontMetrics();
            float activeBase = barY + (barH - (fm.descent - fm.ascent)) * 0.5f - fm.ascent;
            paint.setColor(Color.rgb(244, 247, 243));
            canvas.drawText(active, colX, activeBase, paint);

            primaryRect.setEmpty();
            secondaryRect.setEmpty();
            checkboxRect.setEmpty();

            float y = barY + barH + 34f;
            if (fraction >= 0f) {
                float clamped = Math.max(0f, Math.min(1f, fraction));
                int pct = Math.round(clamped * 100f);
                float barW = maxW - 96f;
                float meterH = 22f;

                paint.setColor(Color.argb(235, 4, 7, 6));
                canvas.drawRect(colX, y, colX + barW, y + meterH, paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(1.5f);
                paint.setColor(Color.rgb(76, 88, 80));
                canvas.drawRect(colX, y, colX + barW, y + meterH, paint);
                paint.setStyle(Paint.Style.FILL);

                float fillW = (barW - 4f) * clamped;
                if (fillW > 0f) {
                    if (meterShader == null) {
                        meterShader = new LinearGradient(0f, y + 2f, 0f, y + meterH - 2f,
                                Color.rgb(234, 211, 162), Color.rgb(158, 130, 76), Shader.TileMode.CLAMP);
                    }
                    paint.setShader(meterShader);
                    canvas.drawRect(colX + 2f, y + 2f, colX + 2f + fillW, y + meterH - 2f, paint);
                    paint.setShader(null);
                    paint.setColor(Color.rgb(244, 247, 243));
                    canvas.drawRect(colX + 2f + Math.max(0f, fillW - 2f), y + 2f, colX + 2f + fillW, y + meterH - 2f,
                            paint);
                }

                for (int i = 0; i <= 20; i++) {
                    float tx = colX + (barW - 1f) * i / 20f;
                    boolean major = (i % 5) == 0;
                    paint.setColor(major ? Color.rgb(122, 136, 126) : Color.rgb(88, 100, 92));
                    canvas.drawRect(tx, y + meterH + 4f, tx + 1f, y + meterH + (major ? 12f : 8f), paint);
                }

                paint.setTypeface(boldFace);
                paint.setTextSize(26f);
                paint.setLetterSpacing(0.06f);
                paint.setColor(Color.rgb(244, 247, 243));
                String pctText = pct + "%";
                float pw = paint.measureText(pctText);
                canvas.drawText(pctText, boxR - pw, y + 20f, paint);

                y += meterH + 56f;
                if (!detail.isEmpty()) {
                    paint.setTypeface(boldFace);
                    paint.setTextSize(24f);
                    paint.setLetterSpacing(0.06f);
                    paint.setColor(Color.rgb(122, 136, 126));
                    canvas.drawText(upper(detail), colX, y, paint);
                }

                if (primaryLabel != null && !primaryLabel.isEmpty()) {
                    paint.setTypeface(regularFace);
                    paint.setTextSize(21f);
                    paint.setLetterSpacing(0.05f);
                    paint.setColor(Color.rgb(88, 100, 92));
                    drawWrapped(canvas, upper(primaryLabel), colX, 608f, maxW, 28f, paint);
                }
            } else {
                paint.setTypeface(regularFace);
                paint.setTextSize(23f);
                paint.setLetterSpacing(0.01f);
                paint.setColor(Color.rgb(194, 204, 196));
                drawWrapped(canvas, detail, colX, y + 22f, maxW + 48f, 32f, paint);

                if (hasCheckbox()) {
                    float bx = colX;
                    float by = 535f;
                    float bs = 22f;
                    boolean focused = pressedButton == 3;
                    paint.setStyle(Paint.Style.FILL);
                    paint.setColor(focused ? Color.rgb(28, 34, 29) : Color.rgb(10, 14, 12));
                    canvas.drawRect(bx, by, bx + bs, by + bs, paint);
                    paint.setStyle(Paint.Style.STROKE);
                    paint.setStrokeWidth(2f);
                    paint.setColor((checkboxChecked || focused) ? Color.rgb(218, 194, 144) : Color.rgb(104, 118, 108));
                    canvas.drawRect(bx, by, bx + bs, by + bs, paint);
                    paint.setStyle(Paint.Style.FILL);
                    if (checkboxChecked) {
                        paint.setColor(Color.rgb(234, 211, 162));
                        canvas.drawRect(bx + 5f, by + 5f, bx + bs - 5f, by + bs - 5f, paint);
                    }
                    paint.setTypeface(regularFace);
                    paint.setTextSize(21f);
                    paint.setLetterSpacing(0.05f);
                    paint.setColor((checkboxChecked || focused) ? Color.rgb(244, 247, 243) : Color.rgb(136, 148, 138));
                    String cbLabel = upper(checkboxLabel);
                    Paint.FontMetrics cfm = paint.getFontMetrics();
                    float cbBase = by + (bs - (cfm.descent - cfm.ascent)) * 0.5f - cfm.ascent;
                    canvas.drawText(cbLabel, bx + 34f, cbBase, paint);
                    float labelW = paint.measureText(cbLabel);
                    checkboxRect.set(colX - 8f, 518f, Math.min(boxR, bx + 34f + labelW + 16f), 570f);
                }

                if (interactive && primaryLabel != null && !primaryLabel.isEmpty()) {
                    float btnY = 588f;
                    float btnH = 60f;
                    paint.setTypeface(boldFace);
                    paint.setTextSize(23f);
                    paint.setLetterSpacing(0.09f);
                    String pLabel = upper(primaryLabel);
                    float pW = Math.max(260f, paint.measureText(pLabel) + 72f);
                    primaryRect.set(colX, btnY, colX + pW, btnY + btnH);
                    drawButton(canvas, primaryRect, pLabel, true, pressedButton == 1);

                    if (secondaryLabel != null && !secondaryLabel.isEmpty()) {
                        String sLabel = upper(secondaryLabel);
                        float sW = Math.max(150f, paint.measureText(sLabel) + 64f);
                        float sx = primaryRect.right + 24f;
                        secondaryRect.set(sx, btnY, sx + sW, btnY + btnH);
                        drawButton(canvas, secondaryRect, sLabel, false, pressedButton == 2);
                    }
                }
            }

            canvas.restore();
        }

        private void drawButton(Canvas canvas, RectF r, String label, boolean primary, boolean pressed) {
            paint.setStyle(Paint.Style.FILL);
            if (primary) {
                paint.setColor(pressed ? Color.rgb(42, 36, 22) : Color.rgb(18, 22, 19));
            } else {
                paint.setColor(pressed ? Color.rgb(30, 34, 31) : Color.rgb(10, 14, 12));
            }
            canvas.drawRect(r, paint);

            // Crisp Black-style vertical end caps and subtle top/bottom border.
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(primary ? 2f : 1.5f);
            paint.setColor(primary ? Color.rgb(218, 194, 144) : Color.rgb(92, 106, 96));
            canvas.drawRect(r, paint);
            paint.setStyle(Paint.Style.FILL);
            if (primary) {
                paint.setColor(Color.rgb(234, 211, 162));
                canvas.drawRect(r.left, r.top, r.left + 4f, r.bottom, paint);
            }

            paint.setTypeface(boldFace);
            paint.setTextSize(23f);
            paint.setLetterSpacing(0.09f);
            paint.setColor(primary ? Color.rgb(246, 248, 244) : Color.rgb(166, 178, 168));
            Paint.FontMetrics lfm = paint.getFontMetrics();
            float lw = paint.measureText(label);
            canvas.drawText(label, r.centerX() - lw * 0.5f, r.centerY() - (lfm.ascent + lfm.descent) * 0.5f, paint);
        }

        private void drawWrapped(Canvas canvas, String text, float x, float y, float maxW, float lineH, Paint p) {
            if (text == null || text.isEmpty()) return;
            String[] paragraphs = text.split("\n", -1);
            float cy = y;
            for (String para : paragraphs) {
                if (para.isEmpty()) {
                    cy += lineH * 0.65f;
                    continue;
                }
                List<String> lines = new ArrayList<String>();
                String[] words = para.split(" ");
                StringBuilder cur = new StringBuilder();
                for (String w : words) {
                    String cand = cur.length() == 0 ? w : (cur.toString() + " " + w);
                    if (cur.length() > 0 && p.measureText(cand) > maxW) {
                        lines.add(cur.toString());
                        cur.setLength(0);
                        cur.append(w);
                    } else {
                        cur.setLength(0);
                        cur.append(cand);
                    }
                }
                if (cur.length() > 0) lines.add(cur.toString());
                for (String line : lines) {
                    canvas.drawText(line, x, cy, p);
                    cy += lineH;
                }
            }
        }

        @Override
        public boolean onTouchEvent(MotionEvent event) {
            if (!interactive) return true;
            float lx = (event.getX() - offsetX) / scale;
            float ly = (event.getY() - offsetY) / scale;
            int hit = 0;
            if (!primaryRect.isEmpty() && primaryRect.contains(lx, ly)) hit = 1;
            else if (!secondaryRect.isEmpty() && secondaryRect.contains(lx, ly)) hit = 2;
            else if (!checkboxRect.isEmpty() && checkboxRect.contains(lx, ly)) hit = 3;

            int action = event.getAction();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE) {
                if (pressedButton != hit) {
                    pressedButton = hit;
                    invalidate();
                }
            } else if (action == MotionEvent.ACTION_UP) {
                pressedButton = 0;
                invalidate();
                if (hit == 1) resolvePrompt(true);
                else if (hit == 2) resolvePrompt(false);
                else if (hit == 3) toggleCheckbox();
            } else if (action == MotionEvent.ACTION_CANCEL) {
                pressedButton = 0;
                invalidate();
            }
            return true;
        }
    }
}
