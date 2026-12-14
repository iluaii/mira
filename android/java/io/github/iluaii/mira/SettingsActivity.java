package io.github.iluaii.mira;

import android.Manifest;
import android.app.Activity;
import android.app.WallpaperManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.Locale;

/** Everything `mira next / fav / prev / show / off / set` does on the desktop, as one screen. */
public class SettingsActivity extends Activity {
    private static final int PICK = 1, AUDIO = 2;
    private LinearLayout root;
    private TextView now, soundStatus, meter;
    private EditText seed;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            String s = Native.now();
            now.setText(s.isEmpty() ? "обои ещё не запущены" : s);
            soundStatus.setText("Звук: " + Sound.status());
            float[] a = Native.audioLevels();
            meter.setText("бас     " + bar(a[0]) + "\nсередина " + bar(a[1]) + "\nверх    " + bar(a[2])
                    + "\nбит     " + bar(a[4]));
            ui.postDelayed(this, 200);
        }
    };

    private int dp(float v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        Prefs.applyAll(this);
        ScrollView sv = new ScrollView(this);
        sv.setFitsSystemWindows(true);
        root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(12), dp(16), dp(32));
        sv.addView(root);
        setContentView(sv);

        TextView title = text("mira", 28);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);
        root.addView(text("Живые обои: каждая сцена — шейдер или симуляция, собранные из случайного числа (seed). "
                + "Касание закручивает и искажает картинку, двойное касание — следующая сцена.", 14));

        Button set = button("Установить как обои", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                setWallpaper();
            }
        });
        root.addView(set);

        header("Сейчас");
        now = text("", 13);
        now.setTypeface(Typeface.MONOSPACE);
        root.addView(now);
        LinearLayout row = new LinearLayout(this);
        row.addView(button("◀ Назад", cmd(2)), weight());
        row.addView(button("★ Нравится", cmd(1)), weight());
        row.addView(button("Дальше ▶", cmd(0)), weight());
        root.addView(row);
        root.addView(button("🎲 Случайная сцена", cmd(6)));
        root.addView(text("«Дальше» учитывает веса групп, ★ и избранное; «Случайная» — любой включённый вид "
                + "с равным шансом и совершенно новый seed.", 12));

        root.addView(text("Поменять в текущей сцене:", 13));
        LinearLayout row3 = new LinearLayout(this);
        row3.addView(small("Числа", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.command(4);
            }
        }), weight());
        row3.addView(small("Формула", mutate(0)), weight());
        row3.addView(small("Цвета", mutate(2)), weight());
        root.addView(row3);
        LinearLayout row4 = new LinearLayout(this);
        row4.addView(small("Искажение", mutate(1)), weight());
        row4.addView(small("Обратная связь", mutate(3)), weight());
        row4.addView(small("Новый seed", mutate(4)), weight());
        root.addView(row4);
        root.addView(text("Числа — 16 параметров плавно уходят к новым значениям, формула та же. "
                + "Формула, цвета, искажение и обратная связь — это гены seed: меняется один, остальное остаётся. "
                + "Новый seed — тот же вид сцены, всё остальное новое.", 12));

        seed = new EditText(this);
        seed.setHint("seed, например 0x1a2b3c4d5e6f7081");
        seed.setSingleLine(true);
        seed.setTypeface(Typeface.MONOSPACE);
        seed.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        root.addView(seed);
        LinearLayout row5 = new LinearLayout(this);
        row5.addView(small("Взять текущий", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String s = Native.now();
                if (s.isEmpty()) return;
                seed.setText(s.split(" ")[0]);
            }
        }), weight());
        row5.addView(small("Копировать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                String s = seed.getText().toString().trim();
                if (s.isEmpty()) {
                    String n = Native.now();
                    if (n.isEmpty()) return;
                    s = n.split(" ")[0];
                    seed.setText(s);
                }
                ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                cm.setPrimaryClip(ClipData.newPlainText("mira seed", s));
                toast("Скопировано: " + s);
            }
        }), weight());
        row5.addView(small("Показать", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                if (Native.showSeed(seed.getText().toString().trim())) toast("Показываю этот seed");
                else toast("Это не seed: нужно число, например 0x1a2b…");
            }
        }), weight());
        root.addView(row5);

        header("Картинка");
        root.addView(text("Сцены «на обоях» (лёд, стекло, чёрная дыра, планета, песок…) искажают эту картинку, "
                + "а её цвета окрашивают остальные сцены.", 13));
        LinearLayout row2 = new LinearLayout(this);
        row2.addView(button("Выбрать картинку", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Intent i = new Intent(Intent.ACTION_GET_CONTENT);
                i.setType("image/*");
                i.addCategory(Intent.CATEGORY_OPENABLE);
                startActivityForResult(Intent.createChooser(i, "Картинка для mira"), PICK);
            }
        }), weight());
        row2.addView(button("Без картинки", new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Prefs.wallFile(SettingsActivity.this).delete();
                Prefs.loadWall(SettingsActivity.this);
                toast("Картинка убрана");
            }
        }), weight());
        root.addView(row2);

        header("Смена сцен");
        slider("Длительность сцены", "duration", 20, 600, 1, "%.0f с");
        slider("Переход", "transition", 1, 20, 1, "%.0f с");
        slider("Скорость", "speed", 0.2f, 2.5f, 0.05f, "×%.2f");

        header("Качество и батарея");
        slider("Разрешение рендера", "scale", 0.25f, 1f, 0.05f, "×%.2f");
        slider("Кадров в секунду", "fps", 10, 60, 5, "%.0f");
        check("Сам снижать качество, если тормозит", "guard");
        check("Ночью темнее и медленнее (23–7)", "night");

        header("Что показывать");
        slider("Абстракции", "abstract", 0, 2, 0.1f, "%.1f");
        slider("На картинке", "wallpaper", 0, 2, 0.1f, "%.1f");
        slider("Симуляции", "simulation", 0, 2, 0.1f, "%.1f");
        slider("Космос", "space", 0, 2, 0.1f, "%.1f");
        slider("Доля избранного", "favorites", 0, 1, 0.05f, "%.2f");
        check("Учиться: ★ и быстрый пропуск меняют шансы видов", "taste");

        header("Звук");
        root.addView(text("Басы раздувают сцену и толкают симуляции, биты дают вспышки и всплески, "
                + "высокие — искры. Слушает, только пока обои видны на экране.", 13));
        sound();
        slider("Чувствительность", "sound_gain", 0.3f, 3f, 0.1f, "×%.1f");
        slider("Сила реакции", "sound_react", 0, 2, 0.1f, "%.1f");
        soundStatus = text("", 13);
        root.addView(soundStatus);
        meter = text("", 13);
        meter.setTypeface(Typeface.MONOSPACE);
        root.addView(meter);

        header("Касание и погода");
        slider("Сила касания", "touch", 0, 2, 0.1f, "%.1f");
        weather();
        check("Снег оседает на местах касаний и внизу", "piles");

        header("Виды сцен");
        root.addView(text("Галочка — вид участвует в смене сцен. ▶ — показать его сейчас.", 13));
        String[] cats = {"Абстракции", "На картинке", "Симуляции", "Космос"};
        String[] kinds = Native.kinds();
        for (int cat = 0; cat < 4; cat++) {
            TextView t = text(cats[cat], 15);
            t.setTypeface(Typeface.DEFAULT_BOLD);
            t.setPadding(0, dp(8), 0, 0);
            root.addView(t);
            for (String k : kinds) {
                int bar = k.indexOf('|');
                if (Integer.parseInt(k.substring(bar + 1)) != cat) continue;
                kindRow(k.substring(0, bar));
            }
        }
    }

    /* while this screen is open the wallpaper is hidden: listen here too, so the meter shows something */
    @Override
    protected void onResume() {
        super.onResume();
        Sound.visible(this, true);
        ui.post(tick);
    }

    @Override
    protected void onPause() {
        ui.removeCallbacks(tick);
        Sound.visible(this, false);
        super.onPause();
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
            toast("Картинка установлена");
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

    private View.OnClickListener mutate(final int gene) {
        return new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.mutate(gene);
            }
        };
    }

    private Button small(String s, View.OnClickListener l) {
        Button b = button(s, l);
        b.setTextSize(13);
        b.setPadding(dp(2), 0, dp(2), 0);
        return b;
    }

    private View.OnClickListener cmd(final int c) {
        return new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.command(c);
                if (c == 1) toast("Сохранено в избранное");
            }
        };
    }

    private void kindRow(final String name) {
        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        final CheckBox cb = new CheckBox(this);
        cb.setText(name);
        cb.setChecked(Prefs.sp(this).getBoolean("kind:" + name, true));
        cb.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(android.widget.CompoundButton b, boolean on) {
                Prefs.sp(SettingsActivity.this).edit().putBoolean("kind:" + name, on).apply();
                Native.set("kind:" + name, on ? 1 : 0);
            }
        });
        row.addView(cb, weight());
        Button show = new Button(this);
        show.setText("▶");
        show.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                Native.show(name);
                toast("Показываю " + name);
            }
        });
        row.addView(show, new LinearLayout.LayoutParams(dp(64), ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(row);
    }

    private static String bar(float v) {
        int n = Math.max(0, Math.min(20, Math.round(v * 14)));
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < 20; i++) b.append(i < n ? '█' : '·');
        return b.toString();
    }

    private void sound() {
        String[] names = {"Выключен", "Что играет на телефоне (музыка, видео)", "Микрофон (звук вокруг)"};
        RadioGroup g = new RadioGroup(this);
        int cur = Math.round(Prefs.get(this, "sound"));
        for (int i = 0; i < names.length; i++) {
            RadioButton r = new RadioButton(this);
            r.setText(names[i]);
            r.setId(2000 + i);
            g.addView(r);
            if (i == cur) r.setChecked(true);
        }
        g.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(RadioGroup group, int id) {
                Prefs.put(SettingsActivity.this, "sound", id - 2000);
                if (id != 2000 && !Sound.allowed(SettingsActivity.this) && Build.VERSION.SDK_INT >= 23)
                    requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, AUDIO);
                Sound.update(SettingsActivity.this);
            }
        });
        root.addView(g);
    }

    @Override
    public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        if (req != AUDIO) return;
        if (Sound.allowed(this)) Sound.update(this);
        else toast("Без разрешения на запись звука реакции на звук не будет");
    }

    private void weather() {
        root.addView(text("Погода", 14));
        String[] names = {"Нет", "Авто (снег зимой)", "Снег", "Дождь", "Гроза"};
        RadioGroup g = new RadioGroup(this);
        int cur = Math.round(Prefs.get(this, "weather"));
        for (int i = 0; i < names.length; i++) {
            RadioButton r = new RadioButton(this);
            r.setText(names[i]);
            r.setId(1000 + i);
            g.addView(r);
            if (i == cur) r.setChecked(true);
        }
        g.setOnCheckedChangeListener(new RadioGroup.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(RadioGroup group, int id) {
                Prefs.put(SettingsActivity.this, "weather", id - 1000);
            }
        });
        root.addView(g);
    }

    private void slider(final String label, final String key, final float min, final float max, final float step,
                        final String fmt) {
        final TextView t = text("", 14);
        t.setPadding(0, dp(6), 0, 0);
        root.addView(t);
        SeekBar s = new SeekBar(this);
        final int steps = Math.round((max - min) / step);
        s.setMax(steps);
        float v = Prefs.get(this, key);
        s.setProgress(Math.round((v - min) / step));
        t.setText(label + ": " + String.format(Locale.US, fmt, v));
        s.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int p, boolean user) {
                float val = min + p * step;
                t.setText(label + ": " + String.format(Locale.US, fmt, val));
                if (user) Prefs.put(SettingsActivity.this, key, val);
            }

            @Override
            public void onStartTrackingTouch(SeekBar sb) {}

            @Override
            public void onStopTrackingTouch(SeekBar sb) {}
        });
        root.addView(s);
    }

    private void check(String label, final String key) {
        CheckBox cb = new CheckBox(this);
        cb.setText(label);
        cb.setChecked(Prefs.get(this, key) > 0.5f);
        cb.setOnCheckedChangeListener(new android.widget.CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(android.widget.CompoundButton b, boolean on) {
                Prefs.put(SettingsActivity.this, key, on ? 1 : 0);
            }
        });
        root.addView(cb);
    }

    private void header(String s) {
        TextView t = text(s, 18);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setPadding(0, dp(20), 0, dp(4));
        root.addView(t);
    }

    private TextView text(String s, float sp) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        return t;
    }

    private Button button(String s, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setOnClickListener(l);
        return b;
    }

    private LinearLayout.LayoutParams weight() {
        return new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1);
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_SHORT).show();
    }
}
