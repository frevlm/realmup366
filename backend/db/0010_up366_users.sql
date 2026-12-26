CREATE TABLE up366_users (
    up366_uid BIGINT PRIMARY KEY CHECK (up366_uid > 0)
);

-- Keep existing binding writes compatible with the previous server on rollback.
CREATE FUNCTION ensure_up366_binding_user() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO up366_users (up366_uid) VALUES (NEW.up366_uid)
    ON CONFLICT (up366_uid) DO NOTHING;
    RETURN NEW;
END;
$$;

CREATE TRIGGER ensure_up366_binding_user
    BEFORE INSERT ON up366_bindings
    FOR EACH ROW EXECUTE FUNCTION ensure_up366_binding_user();

INSERT INTO up366_users (up366_uid)
SELECT up366_uid FROM up366_bindings;

ALTER TABLE up366_bindings
    ADD CONSTRAINT up366_bindings_user_fkey
    FOREIGN KEY (up366_uid) REFERENCES up366_users (up366_uid);
