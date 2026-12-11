package org.generalsvanguard.android;

import android.app.Activity;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.view.WindowInsets;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

/** The look shared by the launcher screens: dark, with the Vanguard gold as the accent. */
final class Ui {
    static final int BACKGROUND = 0xFF101418;
    static final int CARD = 0xFF1B2229;
    static final int ACCENT = 0xFFE0A526;
    static final int TEXT = 0xFFECEFF1;
    static final int MUTED = 0xFF9AA5AE;

    private Ui() {
    }

    static int dp(Activity a, float v) {
        return (int) (v * a.getResources().getDisplayMetrics().density + 0.5f);
    }

    /** A scrolling page with a centred column no wider than a tablet's reading width. */
    static LinearLayout page(Activity a) {
        a.getWindow().setStatusBarColor(BACKGROUND);
        a.getWindow().setNavigationBarColor(BACKGROUND);
        ScrollView scroll = new ScrollView(a);
        scroll.setBackgroundColor(BACKGROUND);
        scroll.setFillViewport(true);
        LinearLayout outer = new LinearLayout(a);
        outer.setGravity(Gravity.CENTER_HORIZONTAL);
        scroll.addView(outer);
        LinearLayout column = new LinearLayout(a);
        column.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(a, 20);
        column.setPadding(pad, pad, pad, pad);
        outer.addView(column, new LinearLayout.LayoutParams(
            Math.min(a.getResources().getDisplayMetrics().widthPixels, dp(a, 640)),
            LinearLayout.LayoutParams.WRAP_CONTENT));
        if (Build.VERSION.SDK_INT >= 35) {
            scroll.setOnApplyWindowInsetsListener((view, windowInsets) -> {
                Insets insets = windowInsets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                view.setPadding(insets.left, insets.top, insets.right, insets.bottom);
                return windowInsets;
            });
        }
        a.setContentView(scroll);
        return column;
    }

    static TextView title(Activity a, LinearLayout parent, CharSequence text, CharSequence subtitle) {
        TextView t = new TextView(a);
        t.setText(text);
        t.setTextSize(30);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setTextColor(ACCENT);
        t.setLetterSpacing(0.04f);
        parent.addView(t);
        if (subtitle != null) {
            TextView s = new TextView(a);
            s.setText(subtitle);
            s.setTextSize(14);
            s.setTextColor(MUTED);
            parent.addView(s);
        }
        return t;
    }

    /** A rounded panel; returns the column to fill. */
    static LinearLayout card(Activity a, LinearLayout parent) {
        LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(CARD);
        bg.setCornerRadius(dp(a, 14));
        card.setBackground(bg);
        int pad = dp(a, 16);
        card.setPadding(pad, pad, pad, pad);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(a, 16);
        parent.addView(card, lp);
        return card;
    }

    static TextView heading(Activity a, LinearLayout parent) {
        TextView t = new TextView(a);
        t.setTextSize(17);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setTextColor(TEXT);
        parent.addView(t);
        return t;
    }

    static TextView text(Activity a, LinearLayout parent, float size, int color) {
        TextView t = new TextView(a);
        t.setTextSize(size);
        t.setTextColor(color);
        t.setPadding(0, dp(a, 4), 0, dp(a, 4));
        parent.addView(t);
        return t;
    }

    /** primary: the filled gold button; otherwise an outlined one. */
    static Button button(Activity a, LinearLayout parent, int text, boolean primary, View.OnClickListener l) {
        return button(a, parent, a.getText(text), primary, l);
    }

    static Button button(Activity a, LinearLayout parent, CharSequence text, boolean primary, View.OnClickListener l) {
        Button b = new Button(a);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextSize(primary ? 18 : 15);
        b.setOnClickListener(l);
        GradientDrawable bg = new GradientDrawable();
        bg.setCornerRadius(dp(a, 10));
        if (primary) {
            bg.setColor(ACCENT);
            b.setTextColor(new ColorStateList(new int[][] {{-android.R.attr.state_enabled}, {}},
                new int[] {0x99101418, 0xFF101418}));
            b.setTypeface(Typeface.DEFAULT_BOLD);
        } else {
            bg.setColor(Color.TRANSPARENT);
            bg.setStroke(dp(a, 1), 0xFF3A4651);
            b.setTextColor(new ColorStateList(new int[][] {{-android.R.attr.state_enabled}, {}},
                new int[] {0x66ECEFF1, TEXT}));
        }
        b.setBackground(bg);
        b.setStateListAnimator(null);
        int h = dp(a, 14);
        b.setPadding(h, h * 3 / 4, h, h * 3 / 4);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(a, 10);
        parent.addView(b, lp);
        return b;
    }

    static Spinner spinner(Activity a, LinearLayout parent, int label, int choices) {
        TextView title = text(a, parent, 15, TEXT);
        title.setText(label);
        Spinner s = new Spinner(a, Spinner.MODE_DROPDOWN);
        ArrayAdapter<CharSequence> adapter = new ArrayAdapter<CharSequence>(a,
                android.R.layout.simple_spinner_item, a.getResources().getTextArray(choices)) {
            @Override
            public View getView(int position, View convert, ViewGroup group) {
                View v = super.getView(position, convert, group);
                ((TextView) v).setTextColor(ACCENT);
                ((TextView) v).setTextSize(16);
                return v;
            }
        };
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        s.setAdapter(adapter);
        s.setMinimumHeight(dp(a, 44));
        s.setId(label);
        title.setLabelFor(label);
        parent.addView(s);
        return s;
    }

    static Switch toggle(Activity a, LinearLayout parent, int label, int note, boolean on) {
        Switch s = new Switch(a);
        s.setText(label);
        s.setId(label);
        s.setTextSize(15);
        s.setTextColor(TEXT);
        s.setChecked(on);
        s.setPadding(0, dp(a, 10), 0, 0);
        s.setThumbTintList(new android.content.res.ColorStateList(
            new int[][] {{android.R.attr.state_checked}, {}}, new int[] {ACCENT, 0xFFB0BEC5}));
        s.setTrackTintList(new android.content.res.ColorStateList(
            new int[][] {{android.R.attr.state_checked}, {}}, new int[] {0x88E0A526, 0x55B0BEC5}));
        parent.addView(s);
        text(a, parent, 13, MUTED).setText(note);
        return s;
    }
    /** Faded while disabled, as the platform button would be. */
    static void enable(View v, boolean enabled) {
        v.setEnabled(enabled);
        v.setAlpha(enabled ? 1f : 0.45f);
    }
}
