package io.github.iluaii.mira;

import android.Manifest;
import android.app.Activity;
import android.app.WallpaperInfo;
import android.app.WallpaperManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.SurfaceTexture;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.InputType;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * The app: a live preview of the engine at the top (the same mira that runs
 * on the home screen; touch it, double tap for the next scene), then what
 * `mira next / fav / prev / show / off / set` do on the desktop, as cards.
 */
public class SettingsActivity extends Activity {
    private static final int PICK = 1, AUDIO = 2;
    private final Handler ui = new Handler(Looper.getMainLooper());

    private LinearLayout col;
    private TextView kindView, detailView, seedView, setButton;
    private EditText seedEdit;
    private Ui.Meter meter;
    private TextView soundStatus;
    private ImageView wallThumb;
    private TextView wallNote;
    private String lastNow = "";

    /* the preview */
    private TextureView preview;
    private Surface surface;
    private long h;
    private long lastDown;
    private float lastX, lastY;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            refreshNow();
            soundStatus.setText(Sound.status());
            float[] a = Native.audioLevels();
            meter.set(a[0], a[1], a[2], a[4]);
            ui.postDelayed(this, 120);
        }
    };

    private int dp(float v) {
        return Ui.dp(this, v);
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        Prefs.applyAll(this);
        Window w = getWindow();
        w.setStatusBarColor(Ui.BG);
        w.setNavigationBarColor(Ui.BG);

        ScrollView sv = new ScrollView(this);
        sv.setBackgroundColor(Ui.BG);
        sv.setFitsSystemWindows(true);
        sv.setVerticalScrollBarEnabled(false);
        col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(14), dp(10), dp(14), dp(40));
        sv.addView(col);
        setContentView(sv);

        hero();
        controls();

        setButton = Ui.pill(this, "Установить как обои", 0);
        setButton.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setWallpaper();
            }
        });
        col.addView(setButton, margins(-1, 4, 0, 4));

        changeCard();
        soundCard();
        rotationCard();
        whatCard();
        kindsCard();
        pictureCard();
        touchCard();
        qualityCard();

        TextView foot = Ui.text(this, "mira · каждая сцена — формула из одного числа", 12, Ui.FAINT, Ui.LIGHT);
        foot.setGravity(Gravity.CENTER);
        col.addView(foot, margins(-1, 24, 0, 0));
    }

    /* ---------- preview ---------- */

    private void hero() {
        int sw = getResources().getDisplayMetrics().widthPixels, sh = getResources().getDisplayMetrics().heightPixels;
        int height = Math.min((int) (sh * 0.56f), (int) ((sw - dp(28)) * 1.35f));
        FrameLayout box = new FrameLayout(this);
        box.setBackground(Ui.round(Ui.CARD, dp(28)));
        Ui.rounded(box, dp(28));
        col.addView(box, new LinearLayout.LayoutParams(-1, height));

        preview = new TextureView(this);
        preview.setOpaque(true);
        preview.setSurfaceTextureListener(new TextureView.SurfaceTextureListener() {
            @Override
            public void onSurfaceTextureAvailable(SurfaceTexture st, int w, int hh) {
                surface = new Surface(st);
                h = Native.create(surface);
            }

            @Override
            public void onSurfaceTextureSizeChanged(SurfaceTexture st, int w, int hh) {
                if (h != 0) Native.resize(h);
            }

            @Override
            public boolean onSurfaceTextureDestroyed(SurfaceTexture st) {
                if (h != 0) Native.destroy(h);
                h = 0;
                if (surface != null) surface.release();
                surface = null;
                return true;
            }

            @Override
            public void onSurfaceTextureUpdated(SurfaceTexture st) {}
        });
        preview.setOnTouchListener(new View.OnTouchListener() {
            @Override
            public boolean onTouch(View v, MotionEvent e) {
                return previewTouch(v, e);
            }
        });
        box.addView(preview, new FrameLayout.LayoutParams(-1, -1));

        /* dusk at the bottom so the words stay readable on any scene */
        View scrim = new View(this);
        scrim.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {0x00000000, 0x00000000, 0xCC05050A}));
        scrim.setClickable(false);
        box.addView(scrim, new FrameLayout.LayoutParams(-1, -1));
        View top = new View(this);
        top.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {0x99000000, 0x00000000}));
        box.addView(top, new FrameLayout.LayoutParams(-1, dp(90)));

        TextView title = Ui.text(this, "mira", 30, Ui.TEXT, Ui.LIGHT);
        title.setLetterSpacing(0.08f);
        FrameLayout.LayoutParams tl = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.START);
        tl.setMargins(dp(20), dp(14), 0, 0);
        box.addView(title, tl);

        TextView hint = Ui.text(this, "касание — закрутить · двойное — дальше", 11, 0xCCFFFFFF, Ui.MEDIUM);
        hint.setPadding(dp(10), dp(5), dp(10), dp(5));
        hint.setBackground(Ui.round(0x55000000, dp(12)));
        FrameLayout.LayoutParams hl = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.END);
        hl.setMargins(0, dp(20), dp(16), 0);
        box.addView(hint, hl);

        LinearLayout info = new LinearLayout(this);
        info.setOrientation(LinearLayout.VERTICAL);
        kindView = Ui.text(this, "", 34, Ui.TEXT, Ui.MEDIUM);
        detailView = Ui.text(this, "", 13, 0xDDFFFFFF, Ui.MEDIUM);
        detailView.setMaxLines(2);
        seedView = Ui.text(this, "", 12, 0x99FFFFFF, Ui.MONO);
        info.addView(kindView);
        info.addView(detailView);
        info.addView(seedView);
        FrameLayout.LayoutParams il = new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM);
        il.setMargins(dp(20), 0, dp(20), dp(18));
        box.addView(info, il);
    }

    private boolean previewTouch(View v, MotionEvent e) {
        if (h == 0) return true;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                v.getParent().requestDisallowInterceptTouchEvent(true);
                long now = SystemClock.uptimeMillis();
                float dx = e.getX() - lastX, dy = e.getY() - lastY;
                boolean twice = now - lastDown < 350 && dx * dx + dy * dy < 150f * 150f;
                Native.touch(h, 0, e.getX(), e.getY());
                if (twice) {
                    Native.touch(h, 3, e.getX(), e.getY());
                    lastDown = 0;
                } else {
                    lastDown = now;
                }
                lastX = e.getX();
                lastY = e.getY();
                break;
            }
            case MotionEvent.ACTION_MOVE:
                Native.touch(h, 1, e.getX(), e.getY());
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                Native.touch(h, 2, e.getX(), e.getY());
                v.getParent().requestDisallowInterceptTouchEvent(false);
                break;
            default:
                break;
        }
        return true;
    }

    private void refreshNow() {
        String s = Native.now();
        if (s.equals(lastNow)) return;
        lastNow = s;
        if (s.isEmpty()) {
            kindView.setText("…");
            detailView.setText("");
            seedView.setText("");
            return;
        }
        int sp = s.indexOf(' ');
        String seed = sp > 0 ? s.substring(0, sp) : s;
        String desc = sp > 0 ? s.substring(sp).trim() : "";
        int bar = desc.indexOf(" | ");
        kindView.setText(bar > 0 ? desc.substring(0, bar) : desc);
        detailView.setText(bar > 0 ? desc.substring(bar + 3).replace(" | ", " · ") : "");
        seedView.setText(seed);
        kindView.setAlpha(0f);
        kindView.animate().alpha(1f).setDuration(400).start();
    }

    private void controls() {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER);
        row.addView(control("⟲", "назад", false, cmd(2)));
        row.addView(control("♥", "нравится", false, new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.command(1);
                toast("Сохранено в избранное");
            }
        }));
        row.addView(control("▶", "дальше", true, cmd(0)));
        row.addView(control("⚄", "случайная", false, cmd(6)));
        col.addView(row, margins(-1, 14, 0, 10));
    }

    private View control(String glyph, String label, boolean strong, View.OnClickListener l) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setGravity(Gravity.CENTER_HORIZONTAL);
        TextView b = Ui.icon(this, glyph, strong);
        if (strong) {
            b.setMinWidth(dp(68));
            b.setMinHeight(dp(68));
            b.setTextSize(24);
        }
        b.setOnClickListener(l);
        c.addView(b);
        TextView t = Ui.text(this, label, 12, Ui.DIM, Ui.MEDIUM);
        t.setGravity(Gravity.CENTER);
        c.addView(t, margins(-2, 6, 0, 0));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
        c.setLayoutParams(lp);
        return c;
    }

    /* ---------- cards ---------- */

    private LinearLayout card(String title, String sub) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setBackground(Ui.round(Ui.CARD, dp(24)));
        c.setPadding(dp(18), dp(16), dp(18), dp(18));
        TextView t = Ui.text(this, title, 19, Ui.TEXT, Ui.MEDIUM);
        c.addView(t);
        if (sub != null) {
            TextView s = Ui.text(this, sub, 13, Ui.DIM, Typeface_regular());
            c.addView(s, margins(-1, 4, 0, 4));
        }
        col.addView(c, margins(-1, 12, 0, 0));
        return c;
    }

    private static android.graphics.Typeface Typeface_regular() {
        return android.graphics.Typeface.create("sans-serif", android.graphics.Typeface.NORMAL);
    }

    private void changeCard() {
        LinearLayout c = card("Изменить сцену",
                "Числа — параметры плавно уходят к новым значениям. Остальное — гены seed: меняется один, прочее остаётся.");
        Ui.Flow f = new Ui.Flow(this);
        f.addView(action("Числа", new Runnable() {
            @Override
            public void run() {
                Native.command(4);
            }
        }));
        f.addView(action("Формула", mut(0)));
        f.addView(action("Цвета", mut(2)));
        f.addView(action("Искажение", mut(1)));
        f.addView(action("Обратная связь", mut(3)));
        f.addView(action("Новый seed", mut(4)));
        c.addView(f, margins(-1, 10, 0, 0));

        TextView st = Ui.text(this, "Seed", 14, Ui.DIM, Ui.MEDIUM);
        c.addView(st, margins(-1, 18, 0, 6));
        seedEdit = new EditText(this);
        seedEdit.setHint("0x1a2b3c4d5e6f7081");
        seedEdit.setHintTextColor(Ui.FAINT);
        seedEdit.setTextColor(Ui.TEXT);
        seedEdit.setTypeface(Ui.MONO);
        seedEdit.setTextSize(15);
        seedEdit.setSingleLine(true);
        seedEdit.setImeOptions(EditorInfo.IME_ACTION_GO);
        seedEdit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        seedEdit.setBackground(Ui.round(Ui.CARD2, dp(16)));
        seedEdit.setPadding(dp(14), dp(12), dp(14), dp(12));
        seedEdit.setOnEditorActionListener(new TextView.OnEditorActionListener() {
            @Override
            public boolean onEditorAction(TextView v, int id, android.view.KeyEvent ev) {
                showSeed();
                return true;
            }
        });
        c.addView(seedEdit);
        LinearLayout row = new LinearLayout(this);
        row.addView(small("Текущий", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String s = Native.now();
                if (!s.isEmpty()) seedEdit.setText(s.split(" ")[0]);
            }
        }), weight(0));
        row.addView(small("Копировать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String s = seedEdit.getText().toString().trim();
                if (s.isEmpty()) {
                    String n = Native.now();
                    if (n.isEmpty()) return;
                    s = n.split(" ")[0];
                    seedEdit.setText(s);
                }
                ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                cm.setPrimaryClip(ClipData.newPlainText("mira seed", s));
                toast("Скопировано");
            }
        }), weight(8));
        row.addView(small("Показать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                showSeed();
            }
        }), weight(8));
        c.addView(row, margins(-1, 10, 0, 0));
    }

    private void showSeed() {
        if (Native.showSeed(seedEdit.getText().toString().trim())) toast("Показываю этот seed");
        else toast("Это не seed: нужно число, например 0x1a2b…");
    }

    private void soundCard() {
        LinearLayout c = card("Звук",
                "Басы раздувают сцену, биты дают вспышки и всплески, высокие — искры. Слушает, только пока обои видны.");
        final String[] names = {"Выкл", "Что играет", "Микрофон"};
        segmented(c, "sound", names, new Runnable() {
            @Override
            public void run() {
                if (Math.round(Prefs.get(SettingsActivity.this, "sound")) != 0 && !Sound.allowed(SettingsActivity.this)
                        && Build.VERSION.SDK_INT >= 23)
                    requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, AUDIO);
                Sound.update(SettingsActivity.this);
            }
        });
        meter = new Ui.Meter(this);
        c.addView(meter, margins(-1, 16, 0, 0));
        soundStatus = Ui.text(this, "", 12, Ui.FAINT, Ui.MEDIUM);
        c.addView(soundStatus, margins(-1, 8, 0, 4));
        slider(c, "Чувствительность", "sound_gain", 0.3f, 3f, 0.1f, "×%.1f");
        slider(c, "Сила реакции", "sound_react", 0, 2, 0.1f, "%.1f");
    }

    private void rotationCard() {
        LinearLayout c = card("Смена сцен", null);
        slider(c, "Длительность сцены", "duration", 20, 600, 5, "%.0f с");
        slider(c, "Переход", "transition", 1, 20, 1, "%.0f с");
        slider(c, "Скорость", "speed", 0.2f, 2.5f, 0.05f, "×%.2f");
    }

    private void whatCard() {
        LinearLayout c = card("Что показывать", "Доли групп при выборе следующей сцены.");
        slider(c, "Абстракции", "abstract", 0, 2, 0.1f, "%.1f");
        slider(c, "На картинке", "wallpaper", 0, 2, 0.1f, "%.1f");
        slider(c, "Симуляции", "simulation", 0, 2, 0.1f, "%.1f");
        slider(c, "Космос", "space", 0, 2, 0.1f, "%.1f");
        slider(c, "Лабиринт", "labyrinth", 0, 2, 0.1f, "%.1f");
        slider(c, "Бумажные гости, раз в", "visitors", 0, 900, 30, "%.0f с");
        TextView vh = Ui.text(this, "Вырезки из лабиринта пролетают над другими сценами. 0 — никогда.", 13, Ui.DIM, Typeface_regular());
        c.addView(vh, margins(-1, 4, 0, 0));
        c.addView(small("Позвать гостя", cmd(7)), margins(-1, 10, 0, 0));
        slider(c, "Избранное", "favorites", 0, 1, 0.05f, "%.2f");
        toggle(c, "Учиться на оценках", "♥ и быстрый пропуск меняют шансы видов", "taste");
    }

    private void kindsCard() {
        LinearLayout c = card("Виды сцен", "Касание — включить или выключить. Долгое касание — показать сейчас.");
        String[] cats = {"Абстракции", "На картинке", "Симуляции", "Космос", "Лабиринт"};
        String[] kinds = Native.kinds();
        for (int cat = 0; cat < cats.length; cat++) {
            TextView t = Ui.text(this, cats[cat], 14, Ui.DIM, Ui.MEDIUM);
            c.addView(t, margins(-1, 16, 0, 8));
            Ui.Flow f = new Ui.Flow(this);
            for (String k : kinds) {
                int bar = k.indexOf('|');
                if (Integer.parseInt(k.substring(bar + 1)) != cat) continue;
                f.addView(kindChip(k.substring(0, bar)));
            }
            c.addView(f);
        }
    }

    private View kindChip(final String name) {
        final TextView t = Ui.chip(this, name);
        t.setSelected(Prefs.sp(this).getBoolean("kind:" + name, true));
        t.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                boolean on = !t.isSelected();
                t.setSelected(on);
                Prefs.sp(SettingsActivity.this).edit().putBoolean("kind:" + name, on).apply();
                Native.set("kind:" + name, on ? 1 : 0);
            }
        });
        t.setOnLongClickListener(new View.OnLongClickListener() {
            @Override
            public boolean onLongClick(View v) {
                Native.show(name);
                toast("Показываю " + name);
                return true;
            }
        });
        return t;
    }

    private void pictureCard() {
        LinearLayout c = card("Картинка",
                "Сцены «на картинке» — лёд, стекло, чёрная дыра, планета, песок — искажают её, а её цвета красят остальные.");
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        wallThumb = new ImageView(this);
        wallThumb.setScaleType(ImageView.ScaleType.CENTER_CROP);
        wallThumb.setBackground(Ui.round(Ui.CARD2, dp(16)));
        Ui.rounded(wallThumb, dp(16));
        row.addView(wallThumb, new LinearLayout.LayoutParams(dp(72), dp(120)));
        LinearLayout btns = new LinearLayout(this);
        btns.setOrientation(LinearLayout.VERTICAL);
        wallNote = Ui.text(this, "", 13, Ui.DIM, Ui.MEDIUM);
        btns.addView(wallNote, margins(-1, 0, 0, 8));
        btns.addView(small("Выбрать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Intent i = new Intent(Intent.ACTION_GET_CONTENT);
                i.setType("image/*");
                i.addCategory(Intent.CATEGORY_OPENABLE);
                startActivityForResult(Intent.createChooser(i, "Картинка для mira"), PICK);
            }
        }), new LinearLayout.LayoutParams(-1, -2));
        btns.addView(quiet("Убрать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Prefs.wallFile(SettingsActivity.this).delete();
                Prefs.loadWall(SettingsActivity.this);
                showThumb();
            }
        }), margins(-1, 8, 0, 0));
        LinearLayout.LayoutParams bl = new LinearLayout.LayoutParams(0, -2, 1);
        bl.setMargins(dp(14), 0, 0, 0);
        row.addView(btns, bl);
        c.addView(row, margins(-1, 12, 0, 0));
        showThumb();
    }

    private void showThumb() {
        File f = Prefs.wallFile(this);
        if (f.exists()) {
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inSampleSize = 8;
            Bitmap bm = BitmapFactory.decodeFile(f.getAbsolutePath(), o);
            wallThumb.setImageBitmap(bm);
            wallNote.setText("Своя картинка");
        } else {
            wallThumb.setImageDrawable(new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                    new int[] {0xFF4D3859, 0xFF2A1F33, 0xFFED8C4D}));
            wallNote.setText("Сейчас — градиент из палитры");
        }
    }

    private void touchCard() {
        LinearLayout c = card("Касание и погода", null);
        slider(c, "Сила касания", "touch", 0, 2, 0.1f, "%.1f");
        TextView t = Ui.text(this, "Погода", 15, Ui.TEXT, Ui.MEDIUM);
        c.addView(t, margins(-1, 16, 0, 8));
        segmented(c, "weather", new String[] {"Нет", "Авто", "Снег", "Дождь", "Гроза"}, null);
        TextView n = Ui.text(this, "Авто — снег зимой.", 12, Ui.FAINT, Ui.MEDIUM);
        c.addView(n, margins(-1, 6, 0, 0));
        toggle(c, "Сугробы", "снег оседает на местах касаний и внизу", "piles");
    }

    private void qualityCard() {
        LinearLayout c = card("Качество и батарея", "Нагрузка есть, только пока обои видны.");
        slider(c, "Разрешение рендера", "scale", 0.25f, 1f, 0.05f, "×%.2f");
        slider(c, "Кадров в секунду", "fps", 10, 60, 5, "%.0f");
        toggle(c, "Подстраивать качество", "снижать разрешение, если не успевает", "guard");
        toggle(c, "Ночной режим", "с 23 до 7 темнее и медленнее", "night");
    }

    /* ---------- controls ---------- */

    private TextView action(String label, final Runnable r) {
        final TextView t = Ui.chip(this, label);
        t.setTextColor(Ui.TEXT);
        t.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                r.run();
                t.setSelected(true);
                ui.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        t.setSelected(false);
                    }
                }, 450);
            }
        });
        return t;
    }

    private Runnable mut(final int gene) {
        return new Runnable() {
            @Override
            public void run() {
                Native.mutate(gene);
            }
        };
    }

    private void segmented(LinearLayout parent, final String key, String[] names, final Runnable after) {
        LinearLayout seg = new LinearLayout(this);
        seg.setBackground(Ui.round(Ui.CARD2, dp(22)));
        seg.setPadding(dp(4), dp(4), dp(4), dp(4));
        final List<TextView> items = new ArrayList<TextView>();
        int cur = Math.round(Prefs.get(this, key));
        for (int i = 0; i < names.length; i++) {
            final int idx = i;
            final TextView t = Ui.text(this, names[i], 14, Ui.DIM, Ui.MEDIUM);
            t.setGravity(Gravity.CENTER);
            t.setSingleLine(true);
            t.setMinHeight(dp(40));
            t.setPadding(dp(4), 0, dp(4), 0);
            items.add(t);
            t.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    for (int j = 0; j < items.size(); j++) style(items.get(j), j == idx);
                    Prefs.put(SettingsActivity.this, key, idx);
                    if (after != null) after.run();
                }
            });
            style(t, i == cur);
            seg.addView(t, new LinearLayout.LayoutParams(0, -2, 1));
        }
        parent.addView(seg, margins(-1, 10, 0, 0));
    }

    private void style(TextView t, boolean on) {
        t.setBackground(on ? Ui.gradient(dp(18)) : null);
        t.setTextColor(on ? Ui.TEXT : Ui.DIM);
    }

    private void slider(LinearLayout parent, final String label, final String key, final float min, final float max,
                        final float step, final String fmt) {
        LinearLayout head = new LinearLayout(this);
        TextView l = Ui.text(this, label, 15, Ui.TEXT, Typeface_regular());
        final TextView val = Ui.text(this, "", 14, Ui.ACCENT, Ui.MONO);
        head.addView(l, new LinearLayout.LayoutParams(0, -2, 1));
        head.addView(val);
        parent.addView(head, margins(-1, 16, 0, 0));
        SeekBar s = new SeekBar(this);
        s.setMax(Math.round((max - min) / step));
        float v = Prefs.get(this, key);
        s.setProgress(Math.round((v - min) / step));
        val.setText(String.format(Locale.US, fmt, v));
        s.setProgressTintList(ColorStateList.valueOf(Ui.ACCENT));
        s.setThumbTintList(ColorStateList.valueOf(0xFFFFFFFF));
        s.setProgressBackgroundTintList(ColorStateList.valueOf(Ui.LINE));
        s.setPadding(dp(8), dp(10), dp(8), dp(6));
        s.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int p, boolean user) {
                float x = min + p * step;
                val.setText(String.format(Locale.US, fmt, x));
                if (user) Prefs.put(SettingsActivity.this, key, x);
            }

            @Override
            public void onStartTrackingTouch(SeekBar sb) {}

            @Override
            public void onStopTrackingTouch(SeekBar sb) {}
        });
        parent.addView(s, new LinearLayout.LayoutParams(-1, -2));
    }

    private void toggle(LinearLayout parent, String label, String sub, final String key) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout txt = new LinearLayout(this);
        txt.setOrientation(LinearLayout.VERTICAL);
        txt.addView(Ui.text(this, label, 15, Ui.TEXT, Typeface_regular()));
        if (sub != null) txt.addView(Ui.text(this, sub, 12, Ui.FAINT, Typeface_regular()));
        row.addView(txt, new LinearLayout.LayoutParams(0, -2, 1));
        final Switch sw = new Switch(this);
        sw.setChecked(Prefs.get(this, key) > 0.5f);
        int[][] st = {{android.R.attr.state_checked}, {}};
        sw.setThumbTintList(new ColorStateList(st, new int[] {0xFFFFFFFF, 0xFFB8B4C4}));
        sw.setTrackTintList(new ColorStateList(st, new int[] {Ui.ACCENT, Ui.LINE}));
        sw.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(android.widget.CompoundButton b, boolean on) {
                Prefs.put(SettingsActivity.this, key, on ? 1 : 0);
            }
        });
        row.addView(sw);
        row.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                sw.toggle();
            }
        });
        parent.addView(row, margins(-1, 16, 0, 0));
    }

    private TextView small(String s, View.OnClickListener l) {
        TextView t = Ui.pill(this, s, 1);
        t.setTextSize(14);
        t.setMinHeight(dp(44));
        t.setOnClickListener(l);
        return t;
    }

    private TextView quiet(String s, View.OnClickListener l) {
        TextView t = Ui.pill(this, s, 2);
        t.setTextSize(14);
        t.setMinHeight(dp(44));
        t.setTextColor(Ui.DIM);
        t.setOnClickListener(l);
        return t;
    }

    private LinearLayout.LayoutParams weight(int leftDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
        lp.setMargins(dp(leftDp), 0, 0, 0);
        return lp;
    }

    private LinearLayout.LayoutParams margins(int width, int top, int side, int bottom) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.setMargins(dp(side), dp(top), dp(side), dp(bottom));
        return lp;
    }

    /* ---------- lifecycle ---------- */

    /* while this screen is open the wallpaper is hidden: the preview runs, and sound is heard here */
    @Override
    protected void onResume() {
        super.onResume();
        if (h != 0) Native.visible(h, true);
        Sound.visible(this, true);
        updateSetButton();
        lastNow = "\u0000";
        ui.post(tick);
    }

    @Override
    protected void onPause() {
        ui.removeCallbacks(tick);
        Sound.visible(this, false);
        if (h != 0) Native.visible(h, false);
        super.onPause();
    }

    private void updateSetButton() {
        WallpaperInfo wi = WallpaperManager.getInstance(this).getWallpaperInfo();
        boolean ours = wi != null && wi.getPackageName().equals(getPackageName());
        if (ours) {
            setButton.setText("✓  Обои установлены");
            setButton.setBackground(Ui.ripple(Ui.round(Ui.CARD2, dp(26)), dp(26)));
            setButton.setTextColor(Ui.DIM);
        } else {
            setButton.setText("Установить как обои");
            setButton.setBackground(Ui.ripple(Ui.gradient(dp(26)), dp(26)));
            setButton.setTextColor(Ui.TEXT);
        }
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        if (req != AUDIO) return;
        if (Sound.allowed(this)) Sound.update(this);
        else toast("Без разрешения на запись звука реакции на звук не будет");
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        if (req != PICK || res != RESULT_OK || data == null || data.getData() == null) return;
        Uri u = data.getData();
        try {
            InputStream in = getContentResolver().openInputStream(u);
            File tmp = new File(getFilesDir(), "wall.tmp");
            OutputStream out = new FileOutputStream(tmp);
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            in.close();
            out.close();
            if (!tmp.renameTo(Prefs.wallFile(this))) throw new Exception("rename");
            Prefs.loadWall(this);
            showThumb();
        } catch (Exception e) {
            toast("Не получилось открыть картинку");
        }
    }

    private void setWallpaper() {
        ComponentName c = new ComponentName(this, MiraWallpaper.class);
        try {
            Intent i = new Intent(WallpaperManager.ACTION_CHANGE_LIVE_WALLPAPER);
            i.putExtra(WallpaperManager.EXTRA_LIVE_WALLPAPER_COMPONENT, c);
            startActivity(i);
        } catch (Exception e) {
            try {
                startActivity(new Intent(WallpaperManager.ACTION_LIVE_WALLPAPER_CHOOSER));
            } catch (Exception e2) {
                toast("Откройте настройки обоев и выберите mira в живых обоях");
            }
        }
    }

    private View.OnClickListener cmd(final int c) {
        return new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.command(c);
            }
        };
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_SHORT).show();
    }
}
