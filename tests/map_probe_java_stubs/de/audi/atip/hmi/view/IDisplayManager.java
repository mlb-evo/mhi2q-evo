package de.audi.atip.hmi.view;
public interface IDisplayManager {
    void switchContext(int ctx, int terminal, Object listener);
    void setUpdateRate(int terminal, int fps);
    int getCurrentContextID(int terminal);
    void setCropping(int id, int terminal, int sx, int sy, int sw, int sh, int dx, int dy, int dw, int dh);
    void setOpacity(int id, int terminal, int opacity);
}
